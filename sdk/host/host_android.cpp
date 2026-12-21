// The Mac host's window and sound parts (window_mac.mm, fps_overlay.mm, spatial_mac.cpp) as they are on Android: an app has one window
// that SDL keeps full screen, no Dock, no Space, no second instance to hand a window over to (a level load starts the other activity,
// main.cpp's RelaunchAndroid), no pointer to hide and no AUSpatialMixer. What the host calls of them does nothing, or says it can't (the first
// start's progress is the activity's own views, over the SDL surface).
#ifdef __ANDROID__
#include <jni.h>

#include "core/log.h"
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

// The first start's progress (first_start.cpp calls these on the thread SDL_main runs on, while the build runs on its own): Android views laid
// over the SDL surface by the activity (GameBase.progressOpen and the methods after it), told about the changes through JNI. The activity's class is
// found from the activity itself: a native thread's FindClass doesn't see the app's classes. Every local reference is deleted each call (this
// thread never returns to Java, so nothing else would). The text and the percent go to Java only when one of them has changed, not at each
// pass of the caller's loop, and what the view shows is also a line of the log (logcat) every ten seconds, as it was before there was a view.
namespace {

struct ProgressMethods {
    jmethodID open = nullptr, show = nullptr, requested = nullptr, close = nullptr;
};

// the activity and its methods, or false (and a line of the log): the caller deletes `activity`
bool Activity(JNIEnv*& env, jobject& activity, ProgressMethods& m) {
    env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    activity = env ? static_cast<jobject>(SDL_GetAndroidActivity()) : nullptr;
    if (!env || !activity) return false;
    static ProgressMethods found;  // a method id stays the same for the class's life
    if (!found.open) {
        jclass cls = env->GetObjectClass(activity);
        found.open = env->GetMethodID(cls, "progressOpen", "(Ljava/lang/String;)V");
        found.show = env->GetMethodID(cls, "progressShow", "(Ljava/lang/String;Ljava/lang/String;DLjava/lang/String;)V");
        found.requested = env->GetMethodID(cls, "progressCloseRequested", "()Z");
        found.close = env->GetMethodID(cls, "progressClose", "()V");
        env->DeleteLocalRef(cls);
        if (env->ExceptionCheck()) env->ExceptionClear();
        if (!found.open || !found.show || !found.requested || !found.close) {
            LOGE("first start: the activity has no progress view methods");
            found = {};
            env->DeleteLocalRef(activity);
            return false;
        }
    }
    m = found;
    return true;
}

// a Java call that threw would leave the exception pending for the next one
void Check(JNIEnv* env, const char* what) {
    if (!env->ExceptionCheck()) return;
    LOGE("first start: %s threw a Java exception", what);
    env->ExceptionDescribe();  // to logcat
    env->ExceptionClear();
}

jstring Text(JNIEnv* env, const std::string& utf8) { return env->NewStringUTF(utf8.c_str()); }  // (ASCII, apart from the heading's and stage's own quotes)

std::string g_shown_heading, g_shown_stage, g_shown_left;
int g_shown_percent = -1;
bool g_open = false;

}  // namespace

bool ProgressOpen(const std::string& title) {
    JNIEnv* env;
    jobject activity;
    ProgressMethods m;
    if (!Activity(env, activity, m)) return false;
    jstring text = Text(env, title);
    env->CallVoidMethod(activity, m.open, text);
    env->DeleteLocalRef(text);
    Check(env, "progressOpen");
    env->DeleteLocalRef(activity);
    g_shown_heading.clear();
    g_shown_stage.clear();
    g_shown_left.clear();
    g_shown_percent = -1;
    g_open = true;
    LOGR("first start: the progress view is open");
    return true;
}

void ProgressShow(const std::string& heading, const std::string& stage, double fraction, const std::string& time_left) {
    if (!g_open) return;
    const int percent = int(fraction * 100.0);
    static uint64_t last_log = 0;
    const uint64_t now = SDL_GetTicks();
    if (!last_log || now - last_log >= 10000) {
        last_log = now;
        LOGR("Game code: %s, %d%%%s%s", stage.c_str(), percent, time_left.empty() ? "" : ", ", time_left.c_str());
    }
    if (percent == g_shown_percent && heading == g_shown_heading && stage == g_shown_stage && time_left == g_shown_left) return;
    JNIEnv* env;
    jobject activity;
    ProgressMethods m;
    if (!Activity(env, activity, m)) return;
    jstring jheading = Text(env, heading), jstage = Text(env, stage), jleft = Text(env, time_left);
    env->CallVoidMethod(activity, m.show, jheading, jstage, jdouble(fraction), jleft);
    env->DeleteLocalRef(jheading);
    env->DeleteLocalRef(jstage);
    env->DeleteLocalRef(jleft);
    Check(env, "progressShow");
    env->DeleteLocalRef(activity);
    g_shown_percent = percent;
    g_shown_heading = heading;
    g_shown_stage = stage;
    g_shown_left = time_left;
}

bool ProgressCloseRequested() {
    if (!g_open) return false;
    JNIEnv* env;
    jobject activity;
    ProgressMethods m;
    if (!Activity(env, activity, m)) return false;
    const bool asked = env->CallBooleanMethod(activity, m.requested) == JNI_TRUE;
    Check(env, "progressCloseRequested");
    env->DeleteLocalRef(activity);
    if (asked) LOGR("first start: the player pressed Back or Stop");
    return asked;
}

// An Android message box (SDL's): it waits for a button on this thread, and Back is "Keep going", the safe answer
bool ProgressAskStop(const std::string& title, const std::string& question) {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Keep going"},
        {0, 1, "Stop"},
    };
    const SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, title.c_str(), question.c_str(), 2, buttons, nullptr};
    int pressed = 0;
    if (!SDL_ShowMessageBox(&box, &pressed)) {
        LOGW("first start: the question could not be shown (%s): the build goes on", SDL_GetError());
        return false;
    }
    LOGR("first start: stop the build? the player says %s", pressed == 1 ? "Stop" : "Keep going");
    return pressed == 1;
}

void ProgressClose() {
    if (!g_open) return;
    g_open = false;
    JNIEnv* env;
    jobject activity;
    ProgressMethods m;
    if (!Activity(env, activity, m)) return;
    env->CallVoidMethod(activity, m.close);
    Check(env, "progressClose");
    env->DeleteLocalRef(activity);
}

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
