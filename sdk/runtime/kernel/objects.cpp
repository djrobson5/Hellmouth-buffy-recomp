#include <algorithm>
#include <chrono>
#include <map>
#include <queue>

#include "kernel/kernel.h"
#include "kernel/rewind.h"

namespace kernel {

namespace {

std::mutex g_dispatch;
std::condition_variable g_cv;

std::mutex g_handles_lock;
std::unordered_map<uint32_t, ObjectRef> g_handles;
uint32_t g_next_handle = 0x1000;

std::mutex g_ptr_lock;
struct PtrEntry {
    ObjectRef obj;
    uint32_t serial;
};
std::unordered_map<uint32_t, PtrEntry> g_by_ptr;
uint32_t g_serial = 1;
constexpr uint32_t kStamp = 0x4A424F4Bu;  // written into WaitListHead.Blink of objects the host tracks

std::mutex g_names_lock;
std::unordered_map<std::string, std::weak_ptr<Object>> g_names;

}  // namespace

std::mutex& DispatchLock() { return g_dispatch; }
void SignalChanged() { g_cv.notify_all(); }

uint32_t NewHandle(ObjectRef obj) {
    std::lock_guard<std::mutex> lock(g_handles_lock);
    uint32_t h = g_next_handle;
    g_next_handle += 4;
    g_handles[h] = std::move(obj);
    return h;
}

ObjectRef FromHandle(uint32_t handle) {
    if (handle == 0xFFFFFFFE) return CurrentRef();  // NtCurrentThread pseudo handle
    std::lock_guard<std::mutex> lock(g_handles_lock);
    auto it = g_handles.find(handle);
    return it == g_handles.end() ? nullptr : it->second;
}

bool CloseHandle(uint32_t handle) {
    std::lock_guard<std::mutex> lock(g_handles_lock);
    return g_handles.erase(handle) != 0;
}

uint32_t DuplicateHandle(uint32_t handle) {
    ObjectRef o = FromHandle(handle);
    return o ? NewHandle(o) : 0;
}

// serial in WaitListHead.Flink, stamp in Blink
static void Stamp(uint32_t guest, uint32_t serial) {
    W32(guest + 8, serial);
    W32(guest + 12, kStamp);
}

void Bind(ObjectRef obj, uint32_t guest) {
    obj->guest = guest;
    std::lock_guard<std::mutex> lock(g_ptr_lock);
    uint32_t serial = g_serial++;
    g_by_ptr[guest] = {obj, serial};
    Stamp(guest, serial);
}

ObjectRef FromPointer(uint32_t guest) {
    if (!guest) return nullptr;
    std::lock_guard<std::mutex> lock(g_ptr_lock);
    auto it = g_by_ptr.find(guest);
    if (it != g_by_ptr.end() && R32(guest + 12) == kStamp && R32(guest + 8) == it->second.serial) return it->second.obj;
    // first sight, or the guest reinitialised the structure: build from the header
    uint8_t type = G<uint8_t>(guest);
    int32_t state = int32_t(R32(guest + 4));
    ObjectRef o;
    switch (type) {
        case 0:
        case 1:
            o = std::make_shared<Object>(ObjType::Event);
            o->notification = type == 0;
            o->signal = state;
            break;
        case 2:
            o = std::make_shared<Object>(ObjType::Mutant);
            o->signal = state;
            break;
        case 5:
            o = std::make_shared<Object>(ObjType::Semaphore);
            o->signal = state;
            o->limit = int32_t(R32(guest + 0x10));
            break;
        case 8:
        case 9:
            o = std::make_shared<Object>(ObjType::Timer);
            o->notification = type == 8;
            o->signal = state;
            break;
        case 6:
            if (it != g_by_ptr.end()) return it->second.obj;  // threads keep their object
            o = std::make_shared<Object>(ObjType::Other);
            break;
        default:
            LOGW("objects: unknown dispatcher type %u at %08X", type, guest);
            if (Current()) LogGuestStack(*Current()->ctx, 64);
            o = std::make_shared<Object>(ObjType::Event);
            o->notification = true;
            o->signal = state;
            break;
    }
    o->guest = guest;
    uint32_t serial = g_serial++;
    g_by_ptr[guest] = {o, serial};
    Stamp(guest, serial);
    return o;
}

ObjectRef FindNamed(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_names_lock);
    auto it = g_names.find(name);
    return it == g_names.end() ? nullptr : it->second.lock();
}

void AddNamed(const std::string& name, ObjectRef obj) {
    std::lock_guard<std::mutex> lock(g_names_lock);
    obj->name = name;
    g_names[name] = obj;
}

void SetSignal(Object& o, int32_t v) {
    o.signal = v;
    if (o.guest) W32(o.guest + 4, uint32_t(v));
}

static uint32_t Me() {
    Thread* t = Current();
    return t ? t->ethread : 1;
}

static bool Satisfied(Object& o, uint32_t me) {
    if (o.type == ObjType::Mutant) return o.signal > 0 || o.owner == me;
    return o.signal > 0;
}

static void Consume(Object& o, uint32_t me) {
    switch (o.type) {
        case ObjType::Event:
        case ObjType::Timer:
            if (!o.notification) SetSignal(o, 0);
            break;
        case ObjType::Semaphore:
            SetSignal(o, o.signal - 1);
            break;
        case ObjType::Mutant:
            if (o.owner == me) {
                o.recursion++;
            } else {
                o.owner = me;
                o.recursion = 1;
                SetSignal(o, 0);
            }
            break;
        default:
            break;
    }
}

int64_t Now100ns() {
    using namespace std::chrono;
    // 1601 to 1970 in 100 ns units
    auto t = duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
    return t / 100 + 116444736000000000ll;
}

int64_t ToDeadline(int64_t due) {
    using namespace std::chrono;
    int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    if (due < 0) return now + (-due) * 100;  // negative due is relative, positive is absolute system time
    int64_t rel = due - Now100ns();
    return now + std::max<int64_t>(rel, 0) * 100;
}

static uint32_t WaitFor(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout, bool alertable) {
    using namespace std::chrono;
    Thread* self = Current();
    uint32_t me = Me();
    bool infinite = timeout == INT64_MAX;
    int64_t deadline = infinite ? 0 : ToDeadline(timeout);
    std::unique_lock<std::mutex> lock(g_dispatch);
    for (;;) {
        if (wait_all) {
            bool all = std::all_of(objs.begin(), objs.end(), [&](const ObjectRef& o) { return o && Satisfied(*o, me); });
            if (all) {
                for (auto& o : objs) Consume(*o, me);
                return kWait0;
            }
        } else {
            for (size_t i = 0; i < objs.size(); i++)
                if (objs[i] && Satisfied(*objs[i], me)) {
                    Consume(*objs[i], me);
                    return kWait0 + uint32_t(i);
                }
        }
        if (self && self->doomed.load()) {  // the rewind stops this thread: it leaves, touching no guest memory
            lock.unlock();
            SuspendPoint();  // does not return for a thread that is to be stopped
            lock.lock();
        }
        if (alertable && self) {
            bool pending;
            {
                std::lock_guard<std::mutex> al(self->apc_lock);
                pending = !self->apcs.empty();
            }
            if (pending) {
                lock.unlock();
                RunApcs(*self);
                return kUserApc;
            }
        }
        if (!infinite) {
            int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
            if (now >= deadline) return kTimeout;
            // bounded so alertable waits notice new APCs
            g_cv.wait_for(lock, nanoseconds(std::min<int64_t>(deadline - now, 50000000)));
        } else {
            g_cv.wait_for(lock, milliseconds(50));
        }
    }
}

uint32_t Wait(const std::vector<ObjectRef>& objs, bool wait_all, int64_t timeout, bool alertable) {
    SuspendPoint();
    Blocking told;
    EnterBlocked(Thread::kWaiting, __builtin_frame_address(0));
    int64_t t = WorkNow();
    uint32_t r = WaitFor(objs, wait_all, timeout, alertable);
    CountWait(WorkNow() - t);
    LeaveBlocked();
    SuspendPoint();
    return r;
}

int32_t SetEvent(Object& o) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 1);
    g_cv.notify_all();
    return old;
}

int32_t ResetEvent(Object& o) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 0);
    return old;
}

int32_t PulseEvent(Object& o) {
    // waiters already blocked cannot be told apart here, so a pulse behaves like set for one pass
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    SetSignal(o, 1);
    g_cv.notify_all();
    return old;
}

int32_t ReleaseSemaphore(Object& o, int32_t count, uint32_t& status) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    int32_t old = o.signal;
    if (o.limit && old + count > o.limit) {
        status = kSemaphoreLimitExceeded;
        return old;
    }
    SetSignal(o, old + count);
    status = kSuccess;
    g_cv.notify_all();
    return old;
}

int32_t ReleaseMutant(Object& o, uint32_t& status) {
    std::lock_guard<std::mutex> lock(g_dispatch);
    uint32_t me = Me();
    if (o.owner != me) {
        status = kMutantNotOwned;
        return o.signal;
    }
    int32_t old = o.signal;
    if (--o.recursion == 0) {
        o.owner = 0;
        SetSignal(o, 1);
        g_cv.notify_all();
    }
    status = kSuccess;
    return old;
}

// timers and DPCs

namespace {

struct TimerEntry {
    int64_t deadline;
    uint64_t seq;
    ObjectRef timer;
    int32_t period_ms;
    uint32_t dpc;
    std::weak_ptr<Thread> apc_thread;
    uint32_t apc_routine, apc_context;
    bool operator>(const TimerEntry& o) const { return deadline > o.deadline; }
};

std::mutex g_timer_lock;
std::condition_variable g_timer_cv;
std::priority_queue<TimerEntry, std::vector<TimerEntry>, std::greater<TimerEntry>> g_timers;
std::unordered_map<Object*, uint64_t> g_timer_seq;  // latest arm per timer, older entries are stale
uint64_t g_seq = 1;
bool g_timer_thread = false;

std::mutex g_dpc_lock;
std::condition_variable g_dpc_cv;
std::deque<std::array<uint32_t, 3>> g_dpcs;
bool g_dpc_thread = false;

}  // namespace

namespace {
std::mutex g_dpc_level;
// a thread that ends with the level (a title's thread at DPC level, one the rewind stops) gives it back
struct DpcLevelOwner {
    bool owned = false;
    ~DpcLevelOwner() {
        if (owned) g_dpc_level.unlock();
    }
};
thread_local DpcLevelOwner t_dpc_level;
bool DpcLockOn() {
    static const bool on = [] {
        const char* e = std::getenv("XBE_DPC_LOCK");
        return !e || e[0] != '0';
    }();
    return on;
}
}  // namespace

void EnterDpcLevel() {
    if (!DpcLockOn() || t_dpc_level.owned) return;
    g_dpc_level.lock();
    t_dpc_level.owned = true;
    // a lock like a title's own to the rewind: a thread parked with it is not one to capture or put back as if it had none
    if (Thread* t = Current()) t->locks_held++;
}

bool OwnsDpcLevel() { return t_dpc_level.owned; }

void LeaveDpcLevel() {
    if (!t_dpc_level.owned) return;
    t_dpc_level.owned = false;
    if (Thread* t = Current()) t->locks_held--;
    g_dpc_level.unlock();
}

DpcLevel::DpcLevel() {
    if (!DpcLockOn()) return;
    EnterDpcLevel();
    uint8_t& irql = G<uint8_t>(Current()->kpcr + 0x24);
    old_ = irql;
    irql = 2;
}

DpcLevel::~DpcLevel() {
    if (!DpcLockOn()) return;
    G<uint8_t>(Current()->kpcr + 0x24) = old_;
    LeaveDpcLevel();
}

void RunDpcs(X86Context& ctx) {
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_dpc_lock);
            g_dpc_cv.wait(lock, [] { return !g_dpcs.empty(); });
        }
        // the gate before the item is taken: one taken while the guest is held would run after a restore that did not know of it
        HostWriter writing;
        std::array<uint32_t, 3> d;
        {
            std::unique_lock<std::mutex> lock(g_dpc_lock);
            if (g_dpcs.empty()) continue;
            d = g_dpcs.front();
            g_dpcs.pop_front();
        }
        uint32_t dpc = d[0];
        G<uint8_t>(dpc + 2) = 0;  // Inserted
        uint32_t routine = R32(dpc + 0x0C), context = R32(dpc + 0x10);  // KDPC.DeferredRoutine and DeferredContext
        if (!routine) continue;
        DpcLevel level;  // after the gate: a thread at DPC level does not park, so the wait here is short and the gate's holder gets its turn
        CallGuest(ctx, routine, {dpc, context, d[1], d[2]});
    }
}

bool RemoveDpc(uint32_t dpc) {
    std::lock_guard<std::mutex> lock(g_dpc_lock);
    bool was = G<uint8_t>(dpc + 2) != 0;  // Inserted
    G<uint8_t>(dpc + 2) = 0;
    for (auto it = g_dpcs.begin(); it != g_dpcs.end();)
        it = (*it)[0] == dpc ? g_dpcs.erase(it) : it + 1;
    return was;
}

void EnsureDpcThread() {
    std::lock_guard<std::mutex> lock(g_dpc_lock);
    if (g_dpc_thread) return;
    g_dpc_thread = true;
    StartHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); });
}

void QueueDpc(uint32_t dpc, uint32_t arg1, uint32_t arg2) {
    std::lock_guard<std::mutex> lock(g_dpc_lock);
    W32(dpc + 0x14, arg1);  // KDPC.SystemArgument1 and 2
    W32(dpc + 0x18, arg2);
    g_dpcs.push_back({dpc, arg1, arg2});
    g_dpc_cv.notify_one();
    if (!g_dpc_thread) {
        g_dpc_thread = true;
        StartHostThread("dpc", [](X86Context& ctx) { RunDpcs(ctx); });
    }
}

static void TimerLoop() {
    using namespace std::chrono;
    std::unique_lock<std::mutex> lock(g_timer_lock);
    for (;;) {
        if (g_timers.empty()) {
            g_timer_cv.wait(lock);
            continue;
        }
        int64_t now = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
        TimerEntry e = g_timers.top();
        if (e.deadline > now) {
            g_timer_cv.wait_for(lock, nanoseconds(e.deadline - now));
            continue;
        }
        // due: the gate is entered with the lock let go (a restore holds the gate and takes the lock), and the queue looked at
        // again after, as the restore may have put another in its place
        lock.unlock();
        HostWriter writing;
        lock.lock();
        if (g_timers.empty() || g_timers.top().seq != e.seq) continue;
        g_timers.pop();
        auto it = g_timer_seq.find(e.timer.get());
        if (it == g_timer_seq.end() || it->second != e.seq) continue;
        {
            std::lock_guard<std::mutex> dl(g_dispatch);
            SetSignal(*e.timer, 1);
            g_cv.notify_all();
        }
        if (e.dpc) QueueDpc(e.dpc, uint32_t(Now100ns()), uint32_t(Now100ns() >> 32));
        if (auto t = e.apc_thread.lock(); t && e.apc_routine)
            QueueApc(*t, e.apc_routine, e.apc_context, uint32_t(Now100ns()), uint32_t(Now100ns() >> 32));
        if (e.period_ms > 0) {
            e.deadline += int64_t(e.period_ms) * 1000000;
            g_timers.push(e);
        } else {
            g_timer_seq.erase(e.timer.get());
        }
    }
}

void SetTimer(ObjectRef timer, int64_t due, int32_t period_ms, uint32_t dpc, std::shared_ptr<Thread> apc_thread,
              uint32_t apc_routine, uint32_t apc_context) {
    std::lock_guard<std::mutex> lock(g_timer_lock);
    if (!g_timer_thread) {
        g_timer_thread = true;
        std::thread(TimerLoop).detach();
    }
    {
        std::lock_guard<std::mutex> dl(g_dispatch);
        SetSignal(*timer, 0);
    }
    uint64_t seq = g_seq++;
    g_timer_seq[timer.get()] = seq;
    g_timers.push({ToDeadline(due), seq, timer, period_ms, dpc, apc_thread, apc_routine, apc_context});
    g_timer_cv.notify_all();
}

bool CancelTimer(Object& timer) {
    std::lock_guard<std::mutex> lock(g_timer_lock);
    return g_timer_seq.erase(&timer) != 0;
}

// ---- the rewind: the object tables, timers and DPCs (kernel/rewind.h)

struct KernelSnapshot::Objects {
    struct Fields {
        ObjectRef obj;
        int32_t signal, limit;
        bool notification;
        uint32_t owner, recursion, exit_code;
    };
    std::unordered_map<uint32_t, ObjectRef> handles;
    uint32_t next_handle = 0;
    std::unordered_map<uint32_t, PtrEntry> by_ptr;
    uint32_t serial = 0;
    std::vector<Fields> fields;  // every object the tables or the timers hold
    std::vector<TimerEntry> timers;
    std::unordered_map<Object*, uint64_t> timer_seq;
    uint64_t seq = 0;
    std::deque<std::array<uint32_t, 3>> dpcs;
};
KernelSnapshot::KernelSnapshot() = default;
KernelSnapshot::~KernelSnapshot() = default;

std::vector<ObjectRef> HandleObjects() {
    std::lock_guard<std::mutex> lock(g_handles_lock);
    std::vector<ObjectRef> v;
    v.reserve(g_handles.size());
    for (auto& [h, o] : g_handles) v.push_back(o);
    return v;
}

void CaptureObjects(KernelSnapshot& out, const std::function<void()>& locked) {
    if (!out.objects) out.objects = std::make_shared<KernelSnapshot::Objects>();
    KernelSnapshot::Objects& o = *out.objects;
    std::scoped_lock all(g_dispatch, g_handles_lock, g_ptr_lock, g_timer_lock, g_dpc_lock);
    if (locked) locked();
    o.handles = g_handles;
    o.next_handle = g_next_handle;
    o.by_ptr = g_by_ptr;
    o.serial = g_serial;
    o.seq = g_seq;
    o.timer_seq = g_timer_seq;
    o.dpcs = g_dpcs;
    o.timers.clear();
    auto q = g_timers;
    while (!q.empty()) {
        o.timers.push_back(q.top());
        q.pop();
    }
    std::unordered_map<Object*, bool> seen;
    auto add = [&](const ObjectRef& r) {
        if (!r || !seen.emplace(r.get(), true).second) return;
        KernelSnapshot::Objects::Fields f{r, r->signal, r->limit, r->notification, r->owner, r->recursion, 0};
        if (r->type == ObjType::Thread) f.exit_code = static_cast<Thread&>(*r).exit_code;
        o.fields.push_back(std::move(f));
    };
    o.fields.clear();
    for (auto& [h, r] : o.handles) add(r);
    for (auto& [a, e] : o.by_ptr) add(e.obj);
    for (auto& e : o.timers) add(e.timer);
}

void RestoreObjects(const KernelSnapshot::Objects& o, int64_t shift, const std::function<void()>& locked) {
    std::scoped_lock all(g_dispatch, g_handles_lock, g_ptr_lock, g_timer_lock, g_dpc_lock);
    if (locked) locked();
    g_handles = o.handles;
    g_next_handle = o.next_handle;
    g_by_ptr = o.by_ptr;
    g_serial = o.serial;
    for (const auto& f : o.fields) {
        Object& r = *f.obj;
        r.signal = f.signal;
        r.limit = f.limit;
        r.notification = f.notification;
        r.owner = f.owner;
        r.recursion = f.recursion;
        if (r.type == ObjType::Thread) static_cast<Thread&>(r).exit_code = f.exit_code;
    }
    // the clock the deadlines are on stands still for the guest, so what was left of each is left now
    g_timers = {};
    for (TimerEntry e : o.timers) {
        e.deadline += shift;
        g_timers.push(e);
    }
    g_timer_seq = o.timer_seq;
    g_seq = o.seq;
    g_dpcs = o.dpcs;
    g_cv.notify_all();
    g_timer_cv.notify_all();
    g_dpc_cv.notify_all();
}

}  // namespace kernel
