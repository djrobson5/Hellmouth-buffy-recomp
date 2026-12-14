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

}  // namespace secrets
