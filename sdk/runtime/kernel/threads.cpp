#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <shared_mutex>

#include "app/app.h"
#include "kernel/kernel.h"
#include "kernel/rewind.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace kernel {

std::atomic<bool> g_rewinding{false};
std::atomic<bool> g_rewind_fail_stop{false};
static std::atomic<int64_t> g_gate_wait_ns{0};

namespace {

thread_local ThreadRef t_current;
std::mutex g_threads_lock;
std::vector<ThreadRef> g_threads;
std::atomic<uint32_t> g_next_id{0x10};

// top of the calling thread's native stack, 0 where there is no way to ask
uintptr_t HostStackBase() {
#if defined(_WIN32)
    return 0;
#elif defined(__APPLE__)
    return uintptr_t(pthread_get_stackaddr_np(pthread_self()));
#else
    pthread_attr_t attr;
    void* addr = nullptr;
    size_t size = 0;
    if (pthread_getattr_np(pthread_self(), &attr)) return 0;
    pthread_attr_getstack(&attr, &addr, &size);
    pthread_attr_destroy(&attr);
    return uintptr_t(addr) + size;
#endif
}

// holding the guest still (QuiesceGuestThreads)
std::shared_timed_mutex g_host_gate;
std::atomic<bool> g_hold{false};
std::atomic<Thread*> g_hold_owner{nullptr};
std::mutex g_hold_lock;
std::condition_variable g_hold_cv;
thread_local int t_writer_depth = 0;

// guest structures per thread
constexpr uint32_t kKpcrSize = 0x400;
constexpr uint32_t kEthreadSize = 0x200;

void SetupGuestBlocks(Thread& t, uint32_t stack_size, uint32_t tls_size) {
    stack_size = std::max<uint32_t>(stack_size, 0x10000);
    tls_size = (tls_size + 3) & ~3u;
    t.stack_top = mem::AllocStack(stack_size + tls_size + 0x1000);
    t.stack_size = stack_size;
    t.kpcr = mem::AllocSystem(kKpcrSize, 64);
    t.ethread = mem::AllocSystem(kEthreadSize, 64);
    // TLS sits at the top of the stack: StackBase + tls_index * 4 must equal TlsData
    t.tls = t.stack_top - tls_size;
    uint32_t k = t.kpcr;
    W32(k + 0x00, 0xFFFFFFFF);                  // NtTib.ExceptionList
    W32(k + 0x04, t.stack_top);                 // NtTib.StackBase
    W32(k + 0x08, t.stack_top - stack_size);    // NtTib.StackLimit
    W32(k + 0x18, k);                           // NtTib.Self
    W32(k + 0x1C, k);                           // SelfPcr
    W32(k + 0x20, k + 0x28);                    // Prcb
    G<uint8_t>(k + 0x24) = 0;                   // Irql
    W32(k + 0x28, t.ethread);                   // PrcbData.CurrentThread
    uint32_t e = t.ethread;
    G<uint8_t>(e + 0) = 6;                      // dispatcher type ThreadObject
    G<uint8_t>(e + 2) = uint8_t(kEthreadSize / 4);  // Header.Size in dwords
    W32(e + 0x1C, t.stack_top);                 // KTHREAD.StackBase
    W32(e + 0x20, t.stack_top - stack_size);    // KTHREAD.StackLimit
    W32(e + 0x28, t.tls);                       // KTHREAD.TlsData
    W32(e + 0x12C, t.id);                       // ETHREAD.UniqueThread
}

void InitContext(Thread& t, X86Context& ctx) {
    std::memset(&ctx, 0, sizeof(ctx));
    ctx.esp = (t.tls & ~15u) - 16;
    ctx.fs_base = t.kpcr;
    ctx.fcw = 0x27F;  // x87 53 bit precision, exceptions masked
    ctx.mxcsr = 0x1F80;  // SSE exceptions masked, round to nearest
    ctx.thread_handle = 0;
    t.ctx = &ctx;
}

void Register(const ThreadRef& t) {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    g_threads.push_back(t);
}

void Unregister(Thread* t) {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    g_threads.erase(std::remove_if(g_threads.begin(), g_threads.end(), [t](const ThreadRef& r) { return r.get() == t; }),
                    g_threads.end());
}

void MarkExited(Thread& t, uint32_t code) {
    t.exit_code = code;
    std::lock_guard<std::mutex> lock(DispatchLock());
    SetSignal(t, 1);
    SignalChanged();
}

void NameHostThread(const char* name) {
#ifdef _WIN32
    wchar_t w[64];
    size_t i = 0;
    for (; name[i] && i < 63; i++) w[i] = wchar_t(name[i]);
    w[i] = 0;
    using Fn = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static Fn set = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (set) set(GetCurrentThread(), w);
#elif defined(__APPLE__)
    pthread_setname_np(name);
#else
    pthread_setname_np(pthread_self(), name);
#endif
}

std::atomic<uint64_t> g_affinity{0};

void ApplyAffinity() {
    uint64_t m = g_affinity.load();
    if (!m) return;
#ifdef _WIN32
    SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(m));
#elif defined(__APPLE__)
    // macOS has no way to bind a thread to a core: the scheduler decides
#else
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < 64; i++)
        if (m >> i & 1) CPU_SET(i, &set);
#ifdef __ANDROID__
    sched_setaffinity(0, sizeof set, &set);  // bionic has no pthread_setaffinity_np; 0 is the calling thread
#else
    pthread_setaffinity_np(pthread_self(), sizeof set, &set);
#endif
#endif
}

// recompiled code nests host frames as deep as the guest's calls, give it room
void Spawn(std::function<void()> fn) {
    auto* f = new std::function<void()>(std::move(fn));
#ifdef _WIN32
    auto entry = [](void* p) -> DWORD {
        ApplyAffinity();
        std::unique_ptr<std::function<void()>> g(static_cast<std::function<void()>*>(p));
        (*g)();
        return 0;
    };
    HANDLE h = ::CreateThread(nullptr, 64u << 20, entry, f, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (h) ::CloseHandle(h);
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u << 20);
    pthread_t th;
    pthread_create(&th, &attr, [](void* p) -> void* {
        ApplyAffinity();
        std::unique_ptr<std::function<void()>> g(static_cast<std::function<void()>*>(p));
        (*g)();
        return nullptr;
    }, f);
    pthread_detach(th);
    pthread_attr_destroy(&attr);
#endif
}

}  // namespace

void SetGuestAffinity(uint64_t mask) { g_affinity.store(mask); }

Thread* Current() { return t_current.get(); }
ThreadRef CurrentRef() { return t_current; }
X86Context& CurrentContext() { return *t_current->ctx; }

// ---- turns (kernel.h) ----
bool g_turns = false;
namespace {
std::mutex g_turn_lock;
std::condition_variable g_turn_cv;
uint64_t g_turn_next = 0, g_turn_serving = 0;  // tickets: the next to hand out, and the one whose turn it is
bool g_turn_held = false;
uint32_t g_turn_holder = 0;        // thread id, for the log
// XBE_PERF=1: once a second, how long threads waited for the turn (under g_turn_lock)
struct TurnPerf {
    std::chrono::steady_clock::time_point since;
    uint32_t takes = 0, waited = 0, over4 = 0;  // turns taken, those that had to wait, and those that waited 4 ms or more
    long long total_us = 0, longest_us = 0;
    uint32_t longest_thread = 0, longest_holder = 0;
} g_turn_perf;
bool TurnPerfOn() {
    static const bool on = [] { const char* e = std::getenv("XBE_PERF"); return e && e[0] == '1'; }();
    return on;
}
void TurnPerfSecond(std::chrono::steady_clock::time_point now) {
    TurnPerf& p = g_turn_perf;
    if (now - p.since < std::chrono::seconds(1)) return;
    if (p.waited)
        LOGI("perf: turns: %u taken, %u waited (%u for 4 ms or more), %.1f ms waited in all, longest %.1f ms (thread %X, thread %X had it)",
             p.takes, p.waited, p.over4, double(p.total_us) / 1e3, double(p.longest_us) / 1e3, p.longest_thread, p.longest_holder);
    p = TurnPerf{};
    p.since = now;
}
thread_local bool t_turn = false;  // one of the title's threads, while it lives
thread_local int t_turn_off = 0;   // OffTurn scopes it is in
thread_local bool t_turn_given = false;  // and whether the outermost gave the turn up (not at DPC level)

void TakeTurn() {
    const uint32_t id = Current() ? Current()->id : 0;
    std::unique_lock<std::mutex> lock(g_turn_lock);
    const uint64_t mine = g_turn_next++;
    const auto ready = [&] { return g_turn_serving == mine && !g_turn_held; };
    const bool perf = TurnPerfOn();
    if (perf) g_turn_perf.takes++;
    if (!ready()) {
        // a long wait is said once it is over, and every two seconds while it lasts (a thread that never gets the turn)
        using namespace std::chrono;
        const auto since = steady_clock::now();
        const auto ms = [&] { return (long long)duration_cast<milliseconds>(steady_clock::now() - since).count(); };
        const uint32_t holder = g_turn_holder;
        while (!g_turn_cv.wait_for(lock, seconds(2), ready))
            LOGW("turns: thread %X has waited %lld ms for its turn, thread %X has it (%llu ahead)", id, ms(), g_turn_holder,
                 (unsigned long long)(mine - g_turn_serving));
        static steady_clock::time_point said;  // under g_turn_lock
        if (const long long waited = ms(); waited >= 100 && steady_clock::now() - said >= seconds(1)) {
            said = steady_clock::now();
            LOGI("turns: thread %X waited %lld ms for its turn (thread %X had it when it asked)", id, waited, holder);
        }
        if (perf) {
            TurnPerf& p = g_turn_perf;
            const long long us = (long long)duration_cast<microseconds>(steady_clock::now() - since).count();
            p.waited++;
            p.over4 += us >= 4000;
            p.total_us += us;
            if (us > p.longest_us) p.longest_us = us, p.longest_thread = id, p.longest_holder = holder;
        }
    }
    if (perf) TurnPerfSecond(std::chrono::steady_clock::now());
    g_turn_held = true;
    g_turn_holder = id;
    g_turn_serving++;
}
void GiveTurn() {
    {
        std::lock_guard<std::mutex> lock(g_turn_lock);
        g_turn_held = false;
    }
    g_turn_cv.notify_all();
}
// the title's thread at its start, and at its end by whichever way it goes
void StartTurns() {
    if (!g_turns) return;
    t_turn = true;
    t_turn_off = 0;
    t_turn_given = false;
    TakeTurn();
}
void EndTurns() {
    if (!t_turn) return;
    t_turn = false;
    if (!t_turn_given) GiveTurn();
}
}  // namespace

void InitTurns() {
    const char* e = std::getenv("XBE_TURNS");
    g_turns = e && (e[0] == '0' || e[0] == '1') ? e[0] == '1' : app::kGame.take_turns;
    if (g_turns) LOGI("kernel: the title's threads take turns");
}
void TurnOff() {
    if (!t_turn || t_turn_off++ != 0 || OwnsDpcLevel()) return;
    t_turn_given = true;
    GiveTurn();
}
void TurnOn() {
    if (!t_turn || --t_turn_off != 0 || !t_turn_given) return;
    t_turn_given = false;
    TakeTurn();
}
void OnTurn::Enter() {
    if (!t_turn || !t_turn_given) return;
    depth_ = t_turn_off;
    t_turn_off = 0;
    t_turn_given = false;
    TakeTurn();
}
void OnTurn::Leave() {
    GiveTurn();
    t_turn_given = true;
    t_turn_off = depth_;
}

std::vector<ThreadRef> Threads() {
    std::lock_guard<std::mutex> lock(g_threads_lock);
    return g_threads;
}

struct StartInfo {
    uint32_t system_routine, start_routine, start_context;
};
static std::unordered_map<Thread*, StartInfo> g_start;
static std::mutex g_start_lock;

ThreadRef CreateThread(uint32_t stack_size, uint32_t tls_size, uint32_t system_routine, uint32_t start_routine,
                       uint32_t start_context, bool suspended) {
    auto t = std::make_shared<Thread>();
    t->id = g_next_id.fetch_add(4);
    SetupGuestBlocks(*t, stack_size, tls_size);
    Bind(t, t->ethread);
    if (suspended) t->suspend = 1;
    std::lock_guard<std::mutex> lock(g_start_lock);
    g_start[t.get()] = {system_routine, start_routine, start_context};
    return t;
}

void StartThread(ThreadRef t) {
    Register(t);
    Spawn([t] {
        t_current = t;
        char name[32];
        std::snprintf(name, sizeof(name), "guest %X", t->id);
        NameHostThread(name);
        t->host_base = HostStackBase();
        X86Context ctx;
        InitContext(*t, ctx);
        {
            std::unique_lock<std::mutex> lock(t->apc_lock);
            t->resume_cv.wait(lock, [&] { return t->suspend.load() <= 0; });
        }
        StartInfo si;
        {
            std::lock_guard<std::mutex> lock(g_start_lock);
            si = g_start[t.get()];
            g_start.erase(t.get());
        }
        t->start_routine = si.start_routine;
        t->system_routine = si.system_routine;
        t->start_context = si.start_context;
        t->kstate = Thread::kRunning;
        SuspendPoint();  // a thread that starts while the guest is held waits for it to be let go
        LOGI("thread %X starts at %08X (%08X, %08X)", t->id, si.system_routine ? si.system_routine : si.start_routine,
             si.start_routine, si.start_context);
        StartTurns();
        uint32_t code;
        if (si.system_routine)
            code = CallGuest(ctx, si.system_routine, {si.start_routine, si.start_context});
        else
            code = CallGuest(ctx, si.start_routine, {si.start_context});
        LOGI("thread %X returned %08X", t->id, code);
        EndTurns();
        MarkExited(*t, code);
        Unregister(t.get());
        t_current.reset();
    });
}

void StartHostThread(const char* name, std::function<void(X86Context&)> fn) {
    auto t = std::make_shared<Thread>();
    t->id = g_next_id.fetch_add(4);
    SetupGuestBlocks(*t, 0x20000, 0x100);
    Bind(t, t->ethread);
    std::string n = name;
    Spawn([t, fn, n] {
        t_current = t;
        NameHostThread(n.c_str());
        t->host_base = HostStackBase();
        t->kstate = Thread::kRunning;
        X86Context ctx;
        InitContext(*t, ctx);
        fn(ctx);
        t_current.reset();
    });
}

void ExitThread(uint32_t code) {
    Thread* t = Current();
    if (t) {
        LOGI("thread %X exits with %08X", t->id, code);
        EndTurns();
        MarkExited(*t, code);
        Unregister(t);
    }
    t_current.reset();
#ifdef _WIN32
    ::ExitThread(code);
#else
    pthread_exit(nullptr);
#endif
}

void Resume(Thread& t) {
    std::lock_guard<std::mutex> lock(t.apc_lock);
    if (t.suspend > 0) t.suspend--;
    t.resume_cv.notify_all();
}

uint32_t Suspend(Thread& t) {
    uint32_t prev = uint32_t(t.suspend++);
    if (&t == Current()) SuspendPoint();
    return prev;
}

void (*g_blocking)(bool done) = nullptr;

void EnterBlocked(uint8_t state, void* frame) {
    if (!Rewinding()) return;  // nothing reads where a thread is until a game rewinds
    Thread* t = Current();
    if (!t) return;
    if (t->ctx) {
        t->k_esp = t->ctx->esp;
        t->k_ret = R32(t->ctx->esp);
    }
    t->host_sp = uintptr_t(frame);
    t->kstate = state;
}

void LeaveBlocked() {
    if (!Rewinding()) return;
    if (Thread* t = Current()) t->kstate = Thread::kRunning;
}

// a thread the rewind stops leaves without a word reaching guest memory (ExitThread would mark the thread's object, which
// the memory being put back may hold something else at)
[[noreturn]] static void QuietExit(Thread& t) {
    LOGI("thread %X stopped by the rewind", t.id);
    EndTurns();
    Unregister(&t);
    t.exited = true;
    t_current.reset();
#ifdef _WIN32
    ::ExitThread(0);
#else
    pthread_exit(nullptr);
#endif
}

void SuspendPoint() {
    Thread* t = Current();
    if (!t) return;
    if (t->doomed.load()) QuietExit(*t);
    if (g_hold.load() && g_hold_owner.load() != t) {
        EnterBlocked(Thread::kParked, __builtin_frame_address(1));  // the kernel call's frame, as where it blocks
        {
            OffTurn off;
            std::unique_lock<std::mutex> lock(g_hold_lock);
            g_hold_cv.wait(lock, [&] { return !g_hold.load() || t->doomed.load(); });
        }
        if (t->doomed.load()) QuietExit(*t);
        t->kstate = Thread::kRunning;
    }
    if (t->suspend.load() <= 0) return;
    EnterBlocked(Thread::kParked, __builtin_frame_address(1));
    {
        OffTurn off;
        std::unique_lock<std::mutex> lock(t->apc_lock);
        t->resume_cv.wait(lock, [&] { return t->suspend.load() <= 0 || t->doomed.load(); });
    }
    if (t->doomed.load()) QuietExit(*t);
    t->kstate = Thread::kRunning;
}

void EnableRewinding() { g_rewinding = true; }

HostWriter::HostWriter() {
    if (!Rewinding()) return;
    counted = true;
    if (t_writer_depth++ == 0) {
        if (!g_host_gate.try_lock_shared()) {  // a hold is on: how long this thread waits for it
            const auto t0 = std::chrono::steady_clock::now();
            g_host_gate.lock_shared();
            const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            int64_t seen = g_gate_wait_ns.load();
            while (ns > seen && !g_gate_wait_ns.compare_exchange_weak(seen, ns)) {}
        }
        owns = true;
    }
}

HostWriter::~HostWriter() {
    if (!counted) return;
    t_writer_depth--;
    if (owns) g_host_gate.unlock_shared();
}

bool StopHostWriters(int timeout_ms) {
    return g_host_gate.try_lock_for(std::chrono::milliseconds(timeout_ms));
}

void StartHostWriters() { g_host_gate.unlock(); }

int64_t TakeGateWaitNs() { return g_gate_wait_ns.exchange(0); }

bool CanMeasureStack() {
#ifdef _WIN32
    return false;
#else
    return true;
#endif
}

void HoldPoint(uint8_t blocked) {
    Thread* t = Current();
    if (!t) return;
    for (;;) {
        t->kstate = Thread::kRunning;  // says it runs before it looks at the hold (the holder sets the hold, then reads the states)
        if (!g_hold.load() || g_hold_owner.load() == t) return;
        t->kstate = blocked;
        OffTurn off;
        std::unique_lock<std::mutex> lock(g_hold_lock);
        g_hold_cv.wait(lock, [&] { return !g_hold.load() || t->doomed.load(); });
    }
}

std::vector<ThreadRef> QuiesceGuestThreads(int timeout_ms) {
    OffTurn off;  // the others reach their blocking calls with the turn
    g_hold_owner = Current();
    g_hold.store(true);  // before the states are read (and a thread says it runs before it looks at this): a thread read as blocked stops when it leaves
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::vector<ThreadRef> loose;
    for (;;) {
        loose.clear();
        for (const ThreadRef& t : Threads())
            if (t.get() != Current() && t->kstate.load() == Thread::kRunning) loose.push_back(t);
        if (loose.empty() || std::chrono::steady_clock::now() >= until) break;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    return loose;
}

void ResumeGuestThreads() {
    {
        std::lock_guard<std::mutex> lock(g_hold_lock);
        g_hold.store(false);
    }
    g_hold_cv.notify_all();
    g_hold_owner = nullptr;
}

void QueueApc(Thread& t, uint32_t routine, uint32_t a1, uint32_t a2, uint32_t a3) {
    std::lock_guard<std::mutex> lock(t.apc_lock);
    t.apcs.push_back({routine, a1, a2, a3});
    SignalChanged();
}

// A thread about to run an APC's guest code while the guest is held waits here, as a thread at a SuspendPoint does: the holder is
// copying guest memory, and a routine run now would write to it. It waits in the state of the call it is blocked in. The thread
// says it is running first and looks at the hold after (the holder sets the hold, then reads the states), so one of the two sees
// the other: either the holder reads Running and waits for the routine to end, or the thread sees the hold and goes back.
static bool HeldAgainstApc(Thread& t) { return g_hold.load() && g_hold_owner.load() != &t; }

bool RunApcs(Thread& t) {
    bool ran = false;
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(t.apc_lock);
            if (t.apcs.empty()) break;
        }
        if (t.doomed.load()) break;  // the wait this was called from sees it at its SuspendPoint
        const uint8_t was = t.kstate.exchange(Thread::kRunning);
        if (HeldAgainstApc(t)) {
            // held: wait where this thread was blocked, not as running
            if (was == Thread::kRunning) EnterBlocked(Thread::kParked, __builtin_frame_address(0));  // not in a call that says where it is
            else t.kstate = was;
            {
                OffTurn off;
                std::unique_lock<std::mutex> lock(g_hold_lock);
                g_hold_cv.wait(lock, [&] { return !g_hold.load() || t.doomed.load(); });
            }
            if (was == Thread::kRunning) t.kstate = Thread::kRunning;
            continue;
        }
        std::array<uint32_t, 4> a;
        {
            std::lock_guard<std::mutex> lock(t.apc_lock);
            if (t.apcs.empty()) {
                if (t.kstate.load() == Thread::kRunning) t.kstate = was;
                break;
            }
            a = t.apcs.front();
            t.apcs.pop_front();
        }
        // the routines are guest code: the thread is running them, whatever call it was blocked in
        CallGuest(*t.ctx, a[0], {a[1], a[2], a[3]});
        if (t.kstate.load() == Thread::kRunning) t.kstate = was;
        ran = true;
    }
    return ran;
}

// ---- the rewind: the threads' part of a snapshot and its restore (kernel/rewind.h)

static void CopyContext(X86Context& to, const X86Context& from) {
    void* host = to.host;  // runtime owned: the thread's own
    uint32_t handle = to.thread_handle;
    to = from;
    to.host = host;
    to.thread_handle = handle;
}

void CaptureThreads(std::vector<ThreadSnap>& out, X86Context& main_ctx, uint64_t main_depth) {
    out.clear();
    for (const ThreadRef& t : Threads()) {
        out.emplace_back();
        ThreadSnap& s = out.back();
        s.t = t;
        s.id = t->id;
        s.start = t->start_routine;
        s.system_routine = t->system_routine;
        s.start_context = t->start_context;
        s.suspend = t->suspend.load();
        s.cs = t->cs_held.load();
        s.locks = t->locks_held.load();
        s.host_work = t->host_work.load();
        if (t.get() == Current()) {
            s.main = true;
            s.ctx = main_ctx;
            s.esp = main_ctx.esp;
            s.ret = R32(main_ctx.esp);
            s.depth = main_depth;
        } else {
            if (t->ctx) s.ctx = *t->ctx;
            s.esp = t->k_esp.load();
            s.ret = t->k_ret.load();
            const uintptr_t sp = t->host_sp.load();
            s.depth = t->host_base && sp ? t->host_base - sp : 0;
        }
        std::lock_guard<std::mutex> lock(t->apc_lock);
        s.apcs = t->apcs;
    }
    std::sort(out.begin(), out.end(), [](const ThreadSnap& a, const ThreadSnap& b) { return a.id < b.id; });
}

bool StopThreads(const std::vector<ThreadRef>& threads, int timeout_ms) {
    for (const ThreadRef& t : threads) t->doomed = true;
    {
        std::lock_guard<std::mutex> lock(g_hold_lock);  // a thread parked in the hold sees it at once
    }
    g_hold_cv.notify_all();
    SignalChanged();  // a thread in a wait looks at its doomed flag when it wakes
    for (const ThreadRef& t : threads) {
        std::lock_guard<std::mutex> lock(t->apc_lock);
        t->resume_cv.notify_all();
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    OffTurn off;  // a thread that still runs needs the turn to reach where it stops
    for (;;) {
        bool all = true;
        for (const ThreadRef& t : threads) all = all && t->exited.load();
        if (all) return !g_rewind_fail_stop.exchange(false);  // (the test's failure comes after every thread has left)
        if (std::chrono::steady_clock::now() >= until) {
            for (const ThreadRef& t : threads)  // a thread still there stays: the restore is given up
                if (!t->exited.load()) t->doomed = false;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

void RestoreThreadState(const ThreadSnap& s) {
    Thread& t = *s.t;
    if (t.ctx) CopyContext(*t.ctx, s.ctx);
    {
        std::lock_guard<std::mutex> lock(t.apc_lock);
        t.apcs = s.apcs;
        t.suspend = s.suspend;
        t.resume_cv.notify_all();
    }
    t.cs_held = s.cs;
    t.locks_held = s.locks;
}

void RestartThread(const ThreadSnap& s) {
    Thread& t = *s.t;
    t.doomed = false;
    t.exited = false;
    t.kstate = Thread::kStarting;
    t.suspend = s.suspend;
    t.cs_held = 0;
    t.locks_held = 0;
    {
        std::lock_guard<std::mutex> lock(g_start_lock);
        g_start[&t] = {s.system_routine, s.start, s.start_context};
    }
    StartThread(s.t);
}

}  // namespace kernel
