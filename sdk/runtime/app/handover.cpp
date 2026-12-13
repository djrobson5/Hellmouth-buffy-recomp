// A title may relaunch itself between the front end and a level (a quick reboot on the Xbox, a new process here).
// The old instance keeps its window up in kernel::Relaunch until this one has presented its first frames, so the
// kept picture stays on screen through the switch. Here the window is created hidden and opens at that point.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cwchar>
#include <thread>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace app {

namespace {
HANDLE g_ready = nullptr;
std::atomic<bool> g_handing{false};

// The previous process (kernel::Relaunch names it in XBE_PREVIOUS_PROCESS): the log says when it has ended, or that it is
// still running 30 s on (issue #10: under Wine it outlived its handover and kept the sound device).
void WatchPrevious() {
    wchar_t text[32];
    const DWORD n = GetEnvironmentVariableW(L"XBE_PREVIOUS_PROCESS", text, 32);
    if (!n || n >= 32) return;
    SetEnvironmentVariableW(L"XBE_PREVIOUS_PROCESS", nullptr);  // not passed on to the process this one may start
    const unsigned long pid = std::wcstoul(text, nullptr, 10);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!process) {
        LOGR("handover: the previous process (%lu) cannot be watched (%lu); it may have ended", pid, GetLastError());
        return;
    }
    std::thread([process, pid] {
        DWORD waited = WaitForSingleObject(process, 30000);
        if (waited == WAIT_TIMEOUT) {
            LOGR("handover: the previous process (%lu) is still running 30 s on", pid);
            waited = WaitForSingleObject(process, INFINITE);
        }
        if (waited == WAIT_OBJECT_0) {
            LOGR("handover: the previous process (%lu) has ended", pid);
            PreviousProcessEnded();
        }
        else LOGR("handover: the previous process (%lu) cannot be watched (%lu)", pid, GetLastError());
        CloseHandle(process);
    }).detach();
}

}  // namespace

bool StartHandover() {
    WatchPrevious();
    g_ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, kernel::HandoverEvent(GetCurrentProcessId()).c_str());
    g_handing = g_ready != nullptr;
    if (g_handing) LOGI("handover: the previous instance waits for the first frames");
    return g_handing;
}

bool HandingOver() { return g_handing; }

void FinishHandover() {
    if (!g_handing.exchange(false)) return;
    OpenGameWindow(false);
    LOGR("handover: first frames shown, the previous process may go");
    SetEvent(g_ready);
    CloseHandle(g_ready);
}

}  // namespace app
