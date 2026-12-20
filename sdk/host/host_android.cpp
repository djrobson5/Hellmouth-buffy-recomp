// The Mac host's window and sound parts (window_mac.mm, fps_overlay.mm, spatial_mac.cpp) as they are on Android: an app has one window
// that SDL keeps full screen, no Dock, no Space, no second instance to hand a window over to (a level load starts the other activity,
// main.cpp's RelaunchAndroid), no pointer to hide and no AUSpatialMixer. What the host calls of them does nothing, or says it can't.
#ifdef __ANDROID__
#include "host.h"
#include "spatial_mac.h"

namespace host {

// no frame rate in a corner of the picture yet: it is the log's FPS_LOG line
bool FpsOverlayShown() { return false; }
void FpsOverlayShow(void*, bool) {}
void FpsOverlayUpdate(double) {}
void LayerKeepHeadroom(void*, double) {}

void WindowSeen(SDL_Window*, bool) {}
void YieldActivation(int) {}
void Activate() {}
void ActivateOther(int) {}
void TakeKeys(SDL_Window*) {}
void TakeFullScreenControls(SDL_Window*, void (*)()) {}
void HidePointer(SDL_Window*, bool) {}
int OpenInstance(const std::string&, const std::vector<std::string>&) { return -1; }

}  // namespace host

namespace audio::spatial {

Unit* Create(uint32_t, std::string* why) {
    if (why) *why = "spatial headphones are a Mac feature";
    return nullptr;
}
bool Process(Unit*, const float*, float*, uint32_t) { return false; }
void Destroy(Unit*) {}

}  // namespace audio::spatial
#endif
