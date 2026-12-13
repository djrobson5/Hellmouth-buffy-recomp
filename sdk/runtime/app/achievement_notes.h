#pragma once
// Who shows the note for an achievement that is earned (app/achievements.cpp), and the line the log gives for it. No platform code, so the
// rule can be checked anywhere (tools/checks/menu_model_check.cpp).
//
// A launcher can show the note itself: Wayfarer (the Mac; it holds a lock beside achievements.txt) or RecompLauncher (it asked the game to hide
// its note). Wayfarer's always counts. RecompLauncher's pop-up cannot show over a game that is full screen (a Space of its own on the Mac, where
// RecompLauncher's Big Picture mode puts it), so there the game shows its own note even though it was asked not to. If RecompLauncher can draw
// there after all, the note shows twice: that is accepted.
namespace ach {

enum class NoteBy : unsigned char {
    Here,            // the game's own note (no launcher shows one)
    Wayfarer,        // the launcher holds its lock
    RecompLauncher,  // it asked the game to hide its note
    HereFullScreen,  // it asked, but the game is full screen: the game's note shows
};

struct NoteFacts {
    bool wayfarer_lock = false;  // a launcher holds the lock beside achievements.txt (Mac)
    bool quiet = false;          // RecompLauncher is connected and asked for the game's note to stay hidden
    bool full_screen = false;    // the window is full screen (Mac; always false on Windows)
};

constexpr NoteBy WhoShowsNote(const NoteFacts& f) {
    if (f.wayfarer_lock) return NoteBy::Wayfarer;
    if (f.quiet) return f.full_screen ? NoteBy::HereFullScreen : NoteBy::RecompLauncher;
    return NoteBy::Here;
}

constexpr bool ShownByGame(NoteBy by) { return by == NoteBy::Here || by == NoteBy::HereFullScreen; }

// the log's reason: why the note is where it is; null when nothing needs saying (the game's own note, as always)
constexpr const char* NoteReason(NoteBy by) {
    switch (by) {
        case NoteBy::Wayfarer: return "Wayfarer shows it (lock held)";
        case NoteBy::RecompLauncher: return "RecompLauncher asked to show it";
        case NoteBy::HereFullScreen: return "shown here: full screen, RecompLauncher's note can't show over it";
        case NoteBy::Here: break;
    }
    return nullptr;
}

}  // namespace ach
