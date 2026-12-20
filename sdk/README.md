# Greenlight

The shared SDK behind native ports of original Xbox games: Hellmouth (Buffy the Vampire Slayer) and Chaos Bleeds, with more to follow. Games are statically recompiled from their x86 XBE into native 64-bit executables for Apple Silicon Macs and Windows. The game's x86 code is translated to C++ ahead of time. The Xbox kernel and the XDK libraries (Direct3D 8, DirectSound, XAPI, XNet) are implemented at the API level, and everything is drawn by native renderers (Vulkan through MoltenVK on the Mac; Vulkan or Direct3D 12 on Windows).

Greenlight began as a fork of Xbox XBE Recomp, which was originally made for porting [Tom Clancy's Splinter Cell: Double Agent](https://github.com/TGP482/SCDoubleAgent-XBERecomp), by way of Athelas. Their licences are kept in `LICENSE` and `ATHELAS-LICENSE`; Greenlight's own work is under `GREENLIGHT-LICENSE`. All three are MIT.

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Using Greenlight in a game

A game repository carries Greenlight as `sdk/`, as a squashed git subtree, so a clone of the game builds with nothing more to fetch. See [docs/maintaining.md](docs/maintaining.md) for taking updates and sending fixes back.

## Checks

`tools/gates_sdk.sh` runs every check of the SDK: the in-game menu, the settings list, the shader code, the Vulkan renderer's reuse, the audio mix and more, none needing a game or game data. Games run it as `sdk/tools/gates_sdk.sh`. See the Checks section of [docs/maintaining.md](docs/maintaining.md).

## Installation

- Put this repository in your game repository as `sdk/`, as a squashed subtree (see [docs/maintaining.md](docs/maintaining.md)).
- In the game's `CMakeLists.txt`:
   ```cmake
   include(sdk/cmake/XbeRecomp.cmake)
   file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp)
   list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
   add_xbe_image(MyGame default.xbe game.toml 128 game)
   ```
- Build with Clang and Ninja (`clang++`, `-fuse-ld=lld`). Zydis, toml++, Dear ImGui and SDL3 are fetched by CMake.

## Game Setup

1. Copy `templates/game` to a new repository and put this SDK in it as `sdk/`. Set `GAME_TITLE`, `GAME_XBE` and `GAME_EXE` at the top of `build.bat` (`GAME_EXE` in `release.bat` too), and the target and xbe in `add_xbe_image` in `CMakeLists.txt`.
2. Put the game's XBE and its data folders in the `assets` folder. No game files, keys or generated code belong in any repository.
3. Run `xbe_symbols`, which `build.bat` does on the first build:
   ```
   xbe_symbols assets\default.xbe sdk\xdk --out config\game.toml
   ```
   This prints the XBE's library versions, picks `xdk/<build>/signatures.toml` and finds the XDK functions and data the host replaces, then writes the config: `[xbe]` with a partition count and the code sections, the `layout.toml` include, `[symbols]` and `[data]`. Misses and ambiguous names are listed and left at 0, which become trapping stubs. It stops when no `signatures.toml` exists for the XBE's build.

   Only a build with the recompiled code in a DLL beside the executable (CMake option `XBE_GAME_CODE_DLL`, MinGW only) needs to know the DLL's name: add `--library <exe>.dll`, which writes `library = "<exe>.dll"` to `[xbe]`, where `<exe>` is the name of the `add_xbe_image` target. CMake stops at configure when the config's `library` is not `<target>.dll`. Without `library` the recompiler writes no `exports.def` or `imports.def`, and the code is linked into the executable as usual.

   With the code in a DLL the game is built on the player's PC (`runtime/app/game_build.h` describes the steps, `game_code.cpp` runs them): the release holds the executable, a `compiler` folder (clang and lld renamed `clang.exe` and `lld-link.exe` with their DLLs, `xbe_recomp.exe`, the game's config tool, `<target>.lib` the executable's import library, `include/cpu` and `include/freestanding`, `xdk/<build>/layout.toml`) and nothing made from the game; see the game's README for the layout and `tools/package_windows.sh` for an example. A game needs its own `Recipe` inputs (`game_code_flags.h` from `xbe_game_code_dll`), a way to make `config/game.toml` from files on the disc (here `buffy_config`), and the files to read from the disc.
4. Fill in `app::kGame` in `src/common/game_info.cpp`: title, window name, log and settings file names, splash, the xbe to exe table, game options, and the hooks for loading, the window, drawing and the pads.
5. Game hooks go in `src/game`. Define `X86_FUNC(sub_XXXXXXXX)` to replace a recompiled function, and call `__imp__sub_XXXXXXXX` to reach the original. `python sdk/tools/symbols/xbe2pe.py config/game.toml game.exe` writes a flat PE with the recompiled functions as exports for Ghidra.
6. Run `build.bat`. One game repo can build several images, one config and `add_xbe_image` each; `--name` sets the config's `generated/<name>`, which is the folder argument of `add_xbe_image`.

A new XDK build needs `xdk/<build>/layout.toml` and signatures made from titles whose configs are complete: `xbe_symbols --sign config/a.toml [config/b.toml] --out sdk/xdk/<build>/signatures.toml`. Signatures are lengths and hashes of the functions with addresses masked, never library code.

## Features

### Recompiler
- **Function Discovery** - Finds every function in the XBE by following direct calls, code pointers and the gaps between known functions.
- **Jump Tables** - Resolves switch tables of every form the Xbox compiler writes, including byte indexed and backwards tables, memcpy tables and copy sleds.
- **C++ Exceptions** - Supports C++ exceptions, with try and catch blocks working as on the Xbox.
- **x87, SSE and MMX** - Translates x87, SSE and MMX instructions, with the x87 register stack tracked at run time.
- **Overridable Functions** - Makes every recompiled function replaceable, allowing a game to override any of them without editing generated code.
- **Instruction Hooks** - Adds `[[hook]]`, which calls a game function before or after any instruction, and can return from or jump within the function.
- **Analysis Overrides** - Adds `[[function]]`, `[[switch]]` and `[xbe] data_ranges` to add functions, set switch targets and mark data the analysis gets wrong.
- **Incremental Builds** - Only rewrites generated files when their content changes, keeping rebuilds fast.
- **XDK Signatures** - Finds the XDK functions and data in a new game automatically and writes its config.
- **LTCG Libraries** - Supports games built with link time code generation, where library functions take their arguments in registers.

### CPU and Kernel
- **Guest Calls** - Adds indirect calls and host calls into game code, with the Xbox's 733 MHz timer and Pentium III CPUID.
- **x87 Precision** - Follows the game's x87 precision setting, giving the same results as on the Xbox.
- **CRT Math** - Computes the game's math functions on the host, fixing math that returned invalid results at random.
- **Kernel** - Implements threads, waits, files, memory, crypto and EEPROM settings, with game files read from host folders or a disc image.
- **Image Switching** - Relaunches into the matching executable when the game loads another XBE, keeping the window on screen without a gap.

### Graphics
- **Direct3D 8** - Implements Direct3D 8 as the XDK does it, including immediate mode draws, palettes, gamma ramps and Direct3D code built into the game.
- **Native Direct3D 12 Renderer** - Translates the Xbox's vertex programs, pixel combiners and fixed function pipeline to HLSL, with rendering on its own thread.
- **Renderer Extensions** - Allows a game to change render targets, add passes and add to the generated shaders through `gpu::Extension`, set with `gpu::SetExtension` from `GameInfo::init`.

### Audio
- **DirectSound** - Mixes sound in software through XAudio2, with Xbox ADPCM, streams, mix bins and the effects image.

### Input
- **Controller** - Supports Xbox, PlayStation and Switch controllers through SDL3, with hot plugging and rumble.

### General
- **Disc Images** - Runs the game from an ISO in the `assets` folder, either a whole disc dump or the game partition, or from the extracted data files.
- **System Link** - System Link can be played over LAN, or by directly connecting to a friend's IP address.
- **Bink Movies** - Fixes Bink movies playing too fast above 30 FPS and crashing on fast reads, for games that use Bink.
- **Crash Dumps** - Writes crash dumps to a `CrashDumps` folder beside the exe.

### Miscellaneous
- **Boot Splash** - Place a `splash.png` (or `.bmp`) beside the exe to display a splash screen at launch.
- **Diagnostics** - Logs frame timing with `XBE_PERF` (the Direct3D 12 and Vulkan renderers write the same lines, so their logs of one spot compare; without it each logs `fps:` every 5 seconds and a `hitch:` line for a frame of 50 ms or more), captures a frame with F3 when `XBE_CAPTURE_DIR` is set and enables the Direct3D 12 debug layer with `XBE_D3D12_DEBUG`. `XBE_VK_NO_REUSE=1` switches off the Vulkan renderer's reuse of the draw before (its repeat path, descriptor sets, constants already in the ring and binds already made), for comparing logs of one spot or working round a bug; `XBE_VK_NO_CONST_REUSE=1` leaves only the constants kept in the ring out of it. The Vulkan renderer keeps its pipeline cache in `vulkan-pipelines.bin` in the shader cache folder, so a start (and each level's new process) finds the pipelines the last one built; `XBE_VK_NO_PIPELINE_FILE=1` neither loads nor saves it. The Vulkan renderer logs every graphics card it finds (`vulkan: GPU n: name (dedicated)`); `XBE_VK_GPU` picks one by that number or a piece of its name (`XBE_VK_GPU=intel`), to test a PC with two cards on the one it would pass over. The renderer needs Vulkan 1.1; `XBE_VK_RENDER_PASSES=1` makes it draw with render passes and framebuffers, as it does on a card without dynamic rendering (to test that path on a card that has it). On macOS and Linux `XBE_VK_LOADER=<path>` loads that Vulkan loader in place of MoltenVK or the system's, so the loader's validation layers can run (`VK_INSTANCE_LAYERS`, `VK_LAYER_PATH`, `VK_DRIVER_FILES`). On Windows a Vulkan that starts but never shows a picture switches the game to Direct3D 12: when acquire or present has failed for 5 seconds before the first frame, the game saves `renderer = "0"` and ends with a message to start it again (exit code 11), and a start that finds `vulkan-start.txt` in the data folder (left by a Vulkan start that ended some other way before its first frame) does the same without asking. `vulkan: first frame presented` in the log marks the first picture. `XBE_VK_TEST_NO_PICTURE=1` makes every acquire fail, to test this; `=2` never gives up, as a hang would, to test the next start.
- **Headless Harness** - Builds and runs a game on Linux without a window, GPU, audio or controller, for testing.
- **SDK Sync** - Game repositories take this repository as a subtree at `sdk/` and send fixes back from there.

## Credits

- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks this follows.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus) for the configs, [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay and [SDL](https://github.com/libsdl-org/SDL) for the window, input and controllers.
- [xemu](https://github.com/xemu-project/xemu) and [Cxbx-Reloaded](https://github.com/Cxbx-Reloaded/Cxbx-Reloaded) as references for the Xbox's hardware and API behaviour. This project does not use emulation or any emulator code.
