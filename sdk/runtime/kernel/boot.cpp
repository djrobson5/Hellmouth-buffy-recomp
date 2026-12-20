#include <algorithm>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <fstream>

#include "app/app.h"
#include "audio/audio.h"
#include "core/log.h"
#include "kernel/kernel.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <spawn.h>
#include <string>
#include "kernel/keeper.h"
#endif
#endif
#include "xbe/xbe.h"

namespace dispatch {
void Init();
uint32_t EntryPoint();
uint32_t KernelThunkAddress(uint32_t ordinal);
}  // namespace dispatch

namespace xnet {
void CloseSockets();  // xdk/xnet.cpp
}

namespace kernel {

uint8_t* g_base = nullptr;
std::string g_launch_file;

namespace {
uint32_t g_saved_data = 0;
bool g_mark = false, g_kept_marked = false;
std::string g_picture, g_kept_picture;  // the last picture the title showed, raw path string with its terminator
constexpr uint32_t kPersistMagic = 0x50535044;  // "DPSP"

std::string PersistFile() { return g_launch_file.substr(0, g_launch_file.find_last_of("/\\") + 1) + "display.bin"; }

// surface header (Common, Data, Lock, Format, Size) then the pixels at +0x40, as the XDK lays out its persisted copy
void LoadPersistedDisplay() {
    std::ifstream f(PersistFile(), std::ios::binary);
    uint32_t head[7] = {};
    if (!f.read(reinterpret_cast<char*>(head), sizeof head) || head[0] != kPersistMagic || !head[4] || head[4] > 0x800000 ||
        head[6] > 1040)
        return;
    uint32_t block = mem::AllocContiguous(0x40 + head[4], 0, 0xFFFFFFFF, 0x1000);
    if (!block || !f.read(static_cast<char*>(HostPtr(block + 0x40)), head[4])) return;
    g_kept_picture.resize(head[6]);
    if (!f.read(g_kept_picture.data(), head[6])) g_kept_picture.clear();
    W32(block, (head[1] & 0xFFFF0000) | 1);
    W32(block + 4, mem::PhysicalFromVirtual(block + 0x40));
    W32(block + 8, 0);
    W32(block + 0xC, head[2]);
    W32(block + 0x10, head[3]);
    g_saved_data = block;
    g_kept_marked = head[5] != 0;
    LOGI("boot: display kept from the previous run, %u bytes%s", head[4], g_kept_marked ? ", marked" : "");
}
}  // namespace

void SavePersistedDisplay(uint32_t common, uint32_t format, uint32_t size, const void* pixels, uint32_t bytes) {
    if (FILE* f = std::fopen(PersistFile().c_str(), "wb")) {
        uint32_t head[7] = {kPersistMagic, common, format, size, bytes, g_mark, uint32_t(g_picture.size())};
        std::fwrite(head, sizeof head, 1, f);
        std::fwrite(pixels, 1, bytes, f);
        std::fwrite(g_picture.data(), 1, g_picture.size(), f);
        std::fclose(f);
    }
}

void MarkPersistedDisplay() { g_mark = true; }
bool KeptDisplayMarked() { return g_kept_marked; }
void SetShownPicture(std::string path) { g_picture = std::move(path); }
const std::string& KeptPicture() { return g_kept_picture; }

uint32_t SavedDataAddress() { return g_saved_data; }
void SetSavedDataAddress(uint32_t surface) { g_saved_data = surface; }
const xbe::Image* g_image = nullptr;
static xbe::Image g_xbe;

bool Boot(std::vector<uint8_t> xbe, const std::string& xbe_name, const std::string& game_dir, const std::string& data_dir) {
    if (!mem::Init()) return false;
    g_base = mem::Base();

    std::string err;
    if (!g_xbe.Parse(std::move(xbe), err)) {
        LOGE("boot: %s: %s", xbe_name.c_str(), err.c_str());
        return false;
    }
    g_image = &g_xbe;
    const xbe::Image& img = g_xbe;
    if (img.entry != dispatch::EntryPoint()) {
        LOGE("boot: %s entry %08X does not match the recompiled entry %08X, wrong executable", xbe_name.c_str(), img.entry,
             dispatch::EntryPoint());
        return false;
    }
    LOGI("boot: title %08X, entry %08X, %zu sections", img.title_id, img.entry, img.sections.size());
    for (auto& l : img.libraries) LOGI("boot: library %-8s %u.%u.%u", l.name.c_str(), l.major, l.minor, l.build);

    mem::ReserveImage(img.base, img.image_size);
    std::memcpy(g_base + img.base, img.file.data(), std::min<size_t>(img.header_size, img.file.size()));
    // XBE header 0x120 points at the section headers, 56 bytes each, +0x18 is the reference count that marks one loaded
    uint32_t sec_hdr = img.U32(0x120);
    for (size_t i = 0; i < img.sections.size(); i++) {
        auto& s = img.sections[i];
        if (!(s.flags & xbe::kPreload)) continue;
        std::memcpy(g_base + s.va, img.file.data() + s.raw, std::min(s.rsize, s.vsize));
        W32(sec_hdr + uint32_t(i) * 56 + 0x18, 1);
    }
    if (app::kGame.loaded) app::kGame.loaded();

    InitTurns();
    InitKernelData();
    dispatch::Init();

    uint32_t missing = 0;
    for (uint32_t slot = img.kernel_thunk;; slot += 4) {
        uint32_t v = R32(slot);
        if (!v) break;
        uint32_t ord = v & 0x7FFFFFFF;  // high bit flags an import by ordinal
        uint32_t data = DataAddress(ord);
        W32(slot, data ? data : dispatch::KernelThunkAddress(ord));
        if (!HasExport(ord)) {
            LOGW("boot: kernel import %u (%s) has no implementation", ord, ExportName(ord));
            missing++;
        }
    }
    LOGI("boot: kernel imports resolved, %u missing", missing);

    MountDefaults(game_dir, data_dir);

    // a quick reboot into this title left its launch data page behind
    g_launch_file = data_dir + "/launch.bin";
    std::ifstream lf(g_launch_file, std::ios::binary);
    if (lf) {
        uint32_t page = mem::AllocContiguous(0x1000, 0, 0xFFFFFFFF, 0x1000);
        lf.read(static_cast<char*>(HostPtr(page)), 0x1000);
        lf.close();
        std::remove(g_launch_file.c_str());
        W32(g_launch_data_page_va, page);
        LOGI("boot: launch data from the previous run, type %u", R32(page));
        LoadPersistedDisplay();
    }
    std::remove(PersistFile().c_str());

    uint32_t tls = 0;
    if (img.tls_addr) tls = ((img.tls.data_end - img.tls.data_start + img.tls.zero_fill + 15) & ~15u) + 4;
    ThreadRef t = CreateThread(std::max<uint32_t>(img.stack_commit, 0x10000), tls, 0, img.entry, 0, false);
    StartThread(t);
    return true;
}

const char* ImageExe(std::string xbe_path) {
    for (char& c : xbe_path) c = char(std::tolower(uint8_t(c)));
    for (auto& [xbe, exe] : app::kGame.images) {
        size_t n = std::strlen(xbe);
        if (xbe_path.size() >= n && xbe_path.compare(xbe_path.size() - n, n, xbe) == 0 &&
            (xbe_path.size() == n || xbe_path[xbe_path.size() - n - 1] == '\\' || xbe_path[xbe_path.size() - n - 1] == ';'))
            return exe;
    }
    return nullptr;
}

std::wstring HandoverEvent(unsigned long process) {
    return L"Local\\" + std::wstring(app::kGame.name) + L"Handover-" + std::to_wstring(process);
}

void (*g_relaunch_hook)() = nullptr;
void (*g_relaunch_host)() = nullptr;
void (*g_save_gpu_caches)() = nullptr;

void Relaunch(const char* exe) {
    if (g_relaunch_hook) g_relaunch_hook();
    if (g_save_gpu_caches) g_save_gpu_caches();  // likewise: the new process loads the renderer's cache files as it starts
    ach::Flush();  // before the new process reads the file
    logx::Flush();
#ifdef _WIN32
    app::VulkanExiting();  // the next process makes its own Vulkan start, or finds the last one showed nothing
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring path = self;
    path = path.substr(0, path.find_last_of(L'\\') + 1) + std::wstring(exe, exe + std::strlen(exe)) + L".exe";
    // the command line keeps its arguments (--instance) behind the new executable
    std::wstring line = GetCommandLineW();
    size_t args = line[0] == L'"' ? line.find(L'"', 1) + 1 : line.find(L' ');
    line = L"\"" + path + L"\"" + (args == std::wstring::npos ? L"" : line.substr(args));
    if (line.find(L"--relaunched") == std::wstring::npos) line += L" --relaunched";  // no boot splash again
    // this process lives on through the handover: the new one binds the same ports
    xnet::CloseSockets();
    // the sound device too: under Wine a second process's XAudio2 took nothing while this one held it (issue #10)
    audio::ReleaseForHandover();
    // the next process logs when this one has ended (app::StartHandover)
    SetEnvironmentVariableW(L"XBE_PREVIOUS_PROCESS", std::to_wstring(GetCurrentProcessId()).c_str());
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        // this window stays up until the new instance shows its first frames (HandoverEvent), so no gap shows
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, HandoverEvent(pi.dwProcessId).c_str());
        AllowSetForegroundWindow(pi.dwProcessId);
        g_relaunching = true;
        LOGR("relaunch: process %lu starts %s.exe; this one goes once it has shown its first frames", pi.dwProcessId, exe);
        // The log carries on in the next process. Nothing more of this one's goes in it: under Wine a late line from here
        // landed on top of the next one's first lines (issue #10).
        logx::Close();
        ResumeThread(pi.hThread);
        HANDLE wait[] = {ready, pi.hProcess};
        if (ready) WaitForMultipleObjects(2, wait, FALSE, 15000);
        if (ready) ::CloseHandle(ready);
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
    } else {
        LOGE("relaunch: cannot start %s.exe (%lu)", exe, GetLastError());
    }
    std::_Exit(0);
#else
    char self[4096] = {};
#ifdef __APPLE__
    uint32_t size = sizeof(self);
    ssize_t n = _NSGetExecutablePath(self, &size) == 0 ? ssize_t(std::strlen(self)) : 0;
#else
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
#endif
    std::string path = std::string(self, n > 0 ? size_t(n) : 0);
    path = path.substr(0, path.find_last_of('/') + 1) + exe;
    setenv("XBE_RELAUNCHED", "1", 1);  // one log a session, as --relaunched on Windows
#ifdef __APPLE__
    // As on Windows, this window stays up until the next instance has shown its first frames, so the window doesn't close
    // and open again. XBE_HANDOVER_FIFO names a pipe it writes to then. From inside an app the next instance is opened
    // as an app of its own (app::HandoverOpen); a bare executable starts it as a process. The arguments (--game,
    // --instance) go along, and none of this process's open files. Under RecompLauncher (kernel/keeper.h) the keeper
    // starts it instead, with these arguments and environment, so that it is the keeper's child as this one is, and
    // the keeper's Stop ends it too: neither of the two ways above would be that.
    xnet::CloseSockets();
    app::HandoverStarting();
    char temp[1024] = {};
    if (!confstr(_CS_DARWIN_USER_TEMP_DIR, temp, sizeof(temp))) std::strcpy(temp, "/tmp/");
    const std::string fifo = std::string(temp) + app::kGame.log + "-handover-" + std::to_string(getpid());
    unlink(fifo.c_str());
    int ready = -1, keep = -1;
    if (mkfifo(fifo.c_str(), 0600) == 0) {
        ready = open(fifo.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        keep = open(fifo.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);  // so that reading waits, before the next one opens it
        setenv("XBE_HANDOVER_FIFO", fifo.c_str(), 1);
    }
    const bool kept = keeper::Active();
    int next = kept ? keeper::Spawn(path.c_str(), *_NSGetArgv(), *_NSGetEnviron()) : app::HandoverOpen(path);
    if (kept && next < 0) {
        LOGE("relaunch: the keeper cannot start %s: %s", path.c_str(), std::strerror(errno));
        if (errno == ETIMEDOUT) {  // the keeper is gone with the request unanswered: an instance may have been started, none is made here
            logx::Flush();
            std::_Exit(keeper::kExitKeeperGone);
        }
    }
    if (next < 0 && !kept) {
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
        posix_spawn_file_actions_t files;
        posix_spawn_file_actions_init(&files);
        for (int fd : {0, 1, 2}) posix_spawn_file_actions_addinherit_np(&files, fd);
        pid_t pid = 0;
        if (const int failed = posix_spawn(&pid, path.c_str(), &files, &attr, *_NSGetArgv(), *_NSGetEnviron()))
            LOGE("relaunch: cannot start %s: %s", path.c_str(), std::strerror(failed));
        else next = int(pid);
        posix_spawn_file_actions_destroy(&files);
        posix_spawnattr_destroy(&attr);
    }
    if (next > 0) {
        g_relaunching = true;  // and the sound goes quiet
        app::HandoverStarted(next);
        LOGI("relaunch: process %d starts, this one waits for its first frames", next);
        logx::Flush();
        const char* how = "didn't show anything in 15 s";
        for (int waited = 0; waited < 15000; waited += 100) {
            pollfd p{ready, POLLIN, 0};
            char byte = 0;
            if (ready >= 0 && poll(&p, 1, 100) > 0 && read(ready, &byte, 1) == 1) {
                how = "took over";
                app::HandoverFinished(next);
                break;
            }
            if (ready < 0) usleep(100000);
            if (kill(next, 0) != 0 && errno == ESRCH) {
                how = "ended before it showed anything";
                break;
            }
        }
        LOGI("relaunch: process %d %s", next, how);
        unlink(fifo.c_str());
        logx::Flush();
        std::_Exit(0);
    }
    if (ready >= 0) close(ready), close(keep), unlink(fifo.c_str());
    unsetenv("XBE_HANDOVER_FIFO");
    keeper::KeepAcrossExec();  // the new program of this process is still the keeper's
    execv(path.c_str(), *_NSGetArgv());
#else
    if (g_relaunch_host) g_relaunch_host();  // an Android app's next instance is another activity (sdk/host/host_android.cpp)
    // the arguments (the game, --instance) go along, as on Windows and macOS: this process's own from /proc
    std::vector<std::string> args;
    {
        std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
        for (std::string a; std::getline(cmdline, a, '\0');) args.push_back(a);
    }
    std::vector<char*> argv{path.data()};
    for (size_t i = 1; i < args.size(); i++) argv.push_back(args[i].data());
    argv.push_back(nullptr);
    execv(path.c_str(), argv.data());
#endif
    LOGE("relaunch: cannot start %s: %s", path.c_str(), std::strerror(errno));
    logx::Flush();
    std::_Exit(0);
#endif
}

void Shutdown(int code) {
#ifdef _WIN32
    app::VulkanExiting();  // a black window closed: the next start uses Direct3D 12 (app/vulkan_check.cpp)
#endif
    TidyHardDisk();
    ach::Flush();
    if (g_save_gpu_caches) g_save_gpu_caches();
    LOGR("Exit (%d)", code);
    logx::Flush();
#ifdef _WIN32
    // DLSS: NVIDIA's Streamline (and the newer copy its driver downloads) crashes in its own clean-up at exit, reading
    // a device the game's threads no longer hold (0xC0000005 in sl.common on the PC, 1.5.1, after "Exit (0)"): with it
    // loaded the process ends without the DLLs' clean-up. Nothing is lost: the log is flushed, the saves are written.
    if (GetModuleHandleW(L"sl.interposer.dll")) TerminateProcess(GetCurrentProcess(), UINT(code));
#endif
    std::_Exit(code);
}

}  // namespace kernel
