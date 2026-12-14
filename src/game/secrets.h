#pragma once
#include <vector>

#include "app/app.h"

struct X86Context;

// The secret-finding assist (secrets.cpp, secret_assist.h): a level's secrets read live from the game's objects when the level is up, for a hint on the pause
// screen and an arrow at the edge of the screen. Both are off unless the player turns them on.
namespace secrets {

// TGameManagerImplementation::MapSet has run: a level has begun
void LevelStarted();
// TGameManagerImplementation::Frame, from ExecuteGame's loop only, on the main thread
void Frame(X86Context& ctx);

// the two settings, for GameInfo::options ([gameplay] secret_hint and secret_arrow, listed after Mid-level checkpoints, in the menu and the settings file and
// not in a launcher: cfg::Desc::menu_only), and their keys, which the menu changes while playing
std::vector<app::Option> Options();
std::vector<const char*> LiveSettings();

// the pause screen is built (TMenuPause::OnLoad) and drawn (OnRender): the secret hint goes under its count
void PauseOpened();
void PauseRender(X86Context& ctx, uint32_t menu);

}  // namespace secrets
