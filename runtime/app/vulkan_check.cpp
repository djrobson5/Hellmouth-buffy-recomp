// Windows: a Vulkan that starts but never shows a picture (issue #6, a black window with the game's sound playing).
// Direct3D 12 takes over when Vulkan's Init fails (xdk/d3d8.cpp), but a Vulkan that starts and then never presents
// a frame used to stay black. Two nets catch that:
//   - the start marker: vulkan-start.txt in the data folder, written once Vulkan's Init has succeeded and removed at
//     the first frame Vulkan presents. An exit before that (the player closing a black window, Task Manager, a crash, a
//     hang) leaves it, unless it comes within Vulkan's first 3 s or is a Fail for another reason. A start that finds it
//     says the last Vulkan start never showed a picture, so Direct3D 12 is chosen and saved.
//   - in the run: acquire has a time limit (gpu/vk.cpp), and when acquire or present has failed for 5 s with no frame
//     ever presented, Direct3D 12 is saved and the game ends with a message to start it again.
// A Vulkan that presents every frame without an error and still shows black is caught by neither; the first frame's log
// line (gpu/vk.cpp) is there to tell that case apart in a player's log.
#ifdef _WIN32
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "app/app.h"
#include "core/log.h"

namespace app {

namespace {
std::atomic<bool> g_marked{false};
std::chrono::steady_clock::time_point g_started;

// a second copy for system link tests (--instance) keeps its own, as it does its own disk
std::filesystem::path Marker() {
    return DataDir() / (Instance() > 1 ? "vulkan-start" + std::to_string(Instance()) + ".txt" : std::string("vulkan-start.txt"));
}

void SwitchToD3D12() {
    Get().renderer = 0;
    Save();
}
}  // namespace

bool VulkanFailedLastStart() {
    if (Get().renderer != 1) return false;
    std::error_code ec;
    if (!std::filesystem::exists(Marker(), ec)) return false;
    LOGR("vulkan: the last Vulkan start never showed a picture, so Direct3D 12 from now on (F10 > Renderer, or "
         "RecompLauncher's Renderer, switches back)");
    SwitchToD3D12();
    std::filesystem::remove(Marker(), ec);
    return true;
}

void VulkanStarting() {
    std::ofstream(Marker(), std::ios::binary | std::ios::trunc)
        << "Vulkan started and has not shown a picture yet. If the game ends before it does, its next start uses "
           "Direct3D 12.\r\n";
    g_started = std::chrono::steady_clock::now();
    g_marked = true;
}

void VulkanCheckDone() {
    if (!g_marked.exchange(false)) return;
    std::error_code ec;
    std::filesystem::remove(Marker(), ec);
}

void VulkanExiting() {
    if (!g_marked) return;
    // the player closed a black window: the marker stays, and the next start uses Direct3D 12. Only within Vulkan's first
    // 3 s, before a picture could be expected anyway, is a close taken as an ordinary one
    if (std::chrono::steady_clock::now() - g_started >= std::chrono::seconds(3)) {
        LOGR("vulkan: ended before Vulkan showed a picture, so the next start uses Direct3D 12");
        return;
    }
    VulkanCheckDone();
}

void VulkanNoPicture(const char* why) {
    LOGR("vulkan: no picture after 5 s (%s), so Direct3D 12 from the next start", why);
    SwitchToD3D12();
    VulkanCheckDone();  // the marker's job is done: the setting holds the choice now
    Fail(kExitNoPicture, L"Vulkan couldn't show the game's picture on this PC, so the game will use Direct3D 12 from "
                         L"now on. Please start the game again.\n\nTo try Vulkan again later, set Renderer back to "
                         L"Vulkan in the F10 menu or in RecompLauncher.");
}

bool VulkanTestNoPicture(bool& give_up) {
    static const char* test = std::getenv("XBE_VK_TEST_NO_PICTURE");
    give_up = !(test && test[0] == '2');
    return test && (test[0] == '1' || test[0] == '2');
}

}  // namespace app
#endif
