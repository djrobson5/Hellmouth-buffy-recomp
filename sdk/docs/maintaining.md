# Maintaining Greenlight and the games that use it

Each game repository holds Greenlight as `sdk/`, a git subtree taken with `--squash`. The game's history gets one
squashed commit per update; the full history and `git blame` live here.

## A new game

```
git subtree add --squash --prefix=sdk https://github.com/djrobson5/Greenlight.git main
```

A game that already has a copy in `sdk/` removes it first (`git rm -r sdk`, commit), then adds the subtree.

## Taking an update

```
git subtree pull --squash --prefix=sdk https://github.com/djrobson5/Greenlight.git main
```

`git subtree` refuses to run with uncommitted changes. If the game's working tree has some, run it in a temporary
worktree (`git worktree add --detach <dir> main`), check the result there, then fast-forward the game's main to it.

After an update, run the SDK checks (`sdk/tools/gates_sdk.sh`, see Checks) and the game's own checks, and build the game.

## Sending a fix back

SDK work can start inside any game. Commit the change to the game first, in commits that touch only `sdk/`, then:

```
git subtree push --prefix=sdk <greenlight-remote-or-path> <branch>
```

The commits arrive in Greenlight with the `sdk/` prefix taken off. Merge the branch into Greenlight's main, then let
the other games take the update.

## Game-specific code

Nothing game-specific belongs in Greenlight. A game describes itself through `app::kGame` (`GameInfo`), its config
(`config/game.toml`), its hooks in `src/game`, and the features it declares (`GameInfo::features`). Differences
between XDK builds live in `xdk/<build>/layout.toml`.

## A new XDK build

A game's config names its XDK build with `[xbe] xdk = <build>`, which includes `xdk/<build>/layout.toml`. The layout
holds the library data offsets the runtime reads, and the render state indices of the build (`RS_*`, which
`runtime/gpu/state.h` takes as `kRs*`); a state the build lacks is `-1`. After changing a layout, run
`tools/render_states.py`: it rewrites `runtime/gpu/render_states_<build>.h`, the copy SDK code built without a game
uses (`-DGREENLIGHT_STATE_XDK=<build>`, 4432 if none is named), and `--check` fails if one differs from its layout.

## Checks

The SDK's checks live in `tools/checks/`, with the code they test, and `tools/gates_sdk.sh` runs all of them. They work from Greenlight's
root (`tools/gates_sdk.sh --logs <folder>`) and from a game (`sdk/tools/gates_sdk.sh --logs <folder>`), from any working folder: each script
finds the SDK where it sits. None needs a game, a window or game data. The script prints one `<check>: N PASS, M FAIL` line for each, keeps
the logs in the folder, runs every check even after a failure, and exits non-zero if any failed. A game's own gates call it first, then run
what is the game's.

It needs `clang++`, `python3` (3.11 or later), `git`, glslang and spirv-tools from Homebrew (`brew install glslang spirv-tools`) for the shader
checks, and toml++ and Dear ImGui for the menu checks. Those two are taken from `TOML_INCLUDE` and `IMGUI`, else from the copies a CMake build
of the game or of Greenlight left behind, else cloned at the tags `cmake/XbeRecomp.cmake` names (the first time needs the network). What the
checks build goes under `build/sdk-checks` of the game or of Greenlight, never inside `sdk/` (`GREENLIGHT_CHECKS_OUT` moves it).

- **surround**: the 5.1 pan gains and the choice of speaker mode, the master volume (`audio/volume.h`: 100% as it was, plain gain below,
  a soft limiter above), the sound groups' gains (`audio/sound_groups.h`: a game's own groups, left alone while they are 1, a change in
  a straight line over one block), and on a Mac "Spatial headphones" through the system's mixer.
- **vk reuse**: the Vulkan renderer's reuse of the draw before, over made up draws, and that every function of `vk.cpp` that records a
  command says so.
- **mips**, **ao shaders**, **shadow shaders**: the generated mip chains, and the occlusion and soft shadow shaders compiled to SPIR-V and
  validated.
- **pixel flags**: the pixel shader a texture flag changes (`kTexWide`, the glow chain's wide taps; `kTexSharp`; `kTexSmooth`): each puts its
  own tap function in the source, each has its own pixel key (the Vulkan renderer's shader cache is keyed by it), and each compiles to SPIR-V.
- **key edit**, **xbe icon**: the rules for changing a key from the menu, and the XBE's dashboard icon decoded from small files made by the
  check.
- **split**: a vertex program's per vertex and per pixel parts, and that `VertexProgramHlsl` still writes what it did (below).
- **menu model**, **menu paint**, **settings filter**: the in-game menu's rules and look and the game-aware settings list, over a made up
  game, `tools/checks/fixture/game_info.cpp`. It is shaped like a real game's declaration (a setting of its own, the host's feature settings,
  the checked ones, achievements, a picture), and the checks' counts come from it. A change to the SDK's settings or menu that is meant to
  change them changes the checks; a game's own `GameInfo` is the game's to check: it stores its `--describe-settings` output and compares.
  A game's own option (`GameInfo::options`) may carry a slider `step`, be listed right `after` another setting (`audio.volume`), and be
  `menu_only` (in the menu and the settings file, left out of `--describe-settings`, so no launcher lists it): the menu model check has the
  step, the settings filter check the order. The menu may also have a button row (`menu::Env::actions`: a label, help, the `after` setting it sits
  under and a callback; no setting, so not in the settings file or `--describe-settings`): the menu model check runs one. The same check has the rule
  for who shows an achievement's note (`app/achievement_notes.h`: Wayfarer's lock, RecompLauncher asking to hide it, a full screen game).
  An achievement may name a counter and a target (`ach::Def::counter`, `target`): the Achievements page shows "82 / 100" on it until it is earned
  (the menu model check; the menu paint check draws it), and nothing else does.
- **render states**: `tools/render_states.py --check`, the generated headers against the XDK layouts.

Mips, shadow shaders, pixel flags, vk reuse and split compile `gpu/state.h` with no game, so they run once for each XDK that has render state numbers
(4432 and 5455, as `<check> (XDK <build>)`); `GREENLIGHT_STATE_XDK=<build>` does the same for one script by hand.

### The vertex program HLSL

`check_split.sh` compares what `VertexProgramHlsl` writes (over the made up programs of `split_cases.h` and 4000 random ones) with a hash
stored in `tools/checks/split_hlsl.sha256`, made from Greenlight e799eb1. A hash needs no history, so it works in a game, where Greenlight's
commits are not. A change meant to alter that HLSL (a new output in `VOut`, say) fails the check; run `tools/checks/check_split.sh --update`,
and say in the commit message that the output changed. To see where two versions differ, `SPLIT_BASE=<commit>` compares byte for byte with
the `shaders.cpp` of that commit of the repository around the SDK and names the first difference.
