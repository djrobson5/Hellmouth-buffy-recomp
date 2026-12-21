# Hellmouth

*Buffy the Vampire Slayer* (Xbox, 2002), running natively on Apple Silicon Macs, Windows and Android. Bring your own disc.

Hellmouth is a static recompilation, not an emulator. The game's x86 code is translated to C++ ahead of time and built into
a Mac program, and the Xbox kernel and libraries are implemented on the Mac. It also adds something the original never had:
28 achievements, built into the game.

<a href="https://recomplauncher.com/game/hellmouth-buffy-recomp"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/X7L02CDZ9E)

> **No game files are included,** and no code generated from them. The app builds the game on your Mac from your own
> copy of the disc, the first time it starts. What it builds contains the recompiled game, so please don't share it. Hellmouth is an unofficial fan
> project, and isn't affiliated with or endorsed by the owners of *Buffy the Vampire Slayer*, The Collective, Fox Interactive,
> Electronic Arts, Microsoft or Apple. Please report problems [here](https://github.com/djrobson5/Hellmouth-buffy-recomp/issues), not to the
> projects credited below.

## Screenshots

Taken from the port, in 4:3 (the front end and movies stay 4:3).

| | |
|---|---|
| ![The main menu, with Buffy under a full moon](docs/screenshots/01-main-menu.png) | ![Close-up of Giles talking in the opening cutscene](docs/screenshots/02-giles-cutscene.png) |
| The main menu | Giles in the opening cutscene |
| ![Over Giles's shoulder, with Buffy facing him outside the Spanish Mission](docs/screenshots/02-alt-giles-and-buffy.png) | ![Buffy seen from behind in the first level, with the HUD showing and a camera tip on screen](docs/screenshots/03-player-takes-over.png) |
| Giles and Buffy at the Spanish Mission | The moment the player takes over |

## Status

**Experimental. It hasn't been played through to the end yet.**

Working: the game installs itself, plays its logos and movies, and its menus work. It runs at 60 frames a second on the GPU
through Vulkan and MoltenVK, at full Retina resolution, with sound, controllers and keyboard. The opening levels have been
played.

Not proven yet:

- **Later levels:** everything past `m00_spanishmission_2` has only been loaded in tests, not played.
- **Achievements:** each one's code has been exercised by scripted play or test drivers, or shares a code path with one that
  has, but none has been earned in a real playthrough. `docs/xdk-4432.md` says how each was tested.
- **Extras:** Level Select and the Hard arenas have been driven through their menus in the headless harness (see "Extras"), not played
  by hand, and the achievement rule for Level Select games has been seen working only on the records of a save.
- **Other Macs:** it has been tested on one machine, an M5 Pro with 64 GB of memory on macOS 27.0.1.
- **Windows:** a Windows release exists (see "Installing it on Windows"). It has been tested on one PC, a laptop with Windows 10
  Home, an Intel CPU and an NVIDIA RTX 4050 laptop GPU: the first start built the game from the disc in a couple of minutes, the
  game played, and achievements were earned. Other GPUs (AMD, Intel) are untested, and so is the D3D12 renderer. Missing there for
  now, compared with the Mac: 120 fps (and F6) and mid-level checkpoints (the setting does nothing on Windows yet).
- **Android:** new in 0.6.0 (see "Installing it on Android"). Tried on a Retroid Pocket 5 (Snapdragon 865, Android 13) and a Pixel 9a
  (Tensor G4, Android 17): the first start built the game on the device, the opening level played at about 60 frames a second, with the
  touch controls and the Retroid's built-in controls, and achievements popped up as on the Mac. Bluetooth and USB controllers and other
  devices are untested.

Levels are very dark near the camera, with hard-edged shadows. That's the game's own lighting, and it matches footage of the
game. The game's Brightness slider (Options, Display) lifts it.

## What you need

- An Apple Silicon Mac (M1 or later) with macOS 13 (Ventura) or later. Nothing else needs installing: the app holds its own compiler.
  (Building it by hand, below, needs the Xcode Command Line Tools and Homebrew.)
- A disc image (`.iso`) of the **USA Xbox release**, or the game partition alone. To check it, `tools/regen.sh` extracts
  `assets/Default.xbe`, whose SHA-1 should be `2583fb651fafc10d47e34daae91fab9a8b9e1494`. Whole-disc images hash differently
  from each other, so that file is the one to compare. The port hooks exact addresses in this build, so other releases aren't
  expected to work; `--any-release` lets one start if you want to try.
- About 500 MB of free disk while the game is built from the disc at the first start (15 seconds on an 18 core M5 Pro; longer on a
  smaller Mac), and no network.

## Installing it

1. Download `Hellmouth-<version>-macos-arm64.zip` from [Releases](https://github.com/djrobson5/Hellmouth-buffy-recomp/releases/latest)
   and unzip it. It unzips to a folder named `Hellmouth-<version>-macos-arm64` holding `Buffy.app` and a `README.txt`.
2. Drag `Buffy.app` to your Applications folder and open it. macOS may say it can't check the app for malware, because the app is
   signed ad hoc and not by an Apple developer account: choose Open Anyway in System Settings, Privacy & Security (macOS 15 and later),
   or Control-click the app and choose Open (macOS 13 and 14). You do this once.
3. Choose your disc image when it asks. The first start builds the game from it (a minute or so, once), then the game starts.

`README.txt` in the folder has the rest: where saves are kept, how to carry saves over from the old installed app, and what to do if
something goes wrong. Your saves, settings and logs are in `~/Library/Application Support/Buffy`, outside the app.

**With RecompLauncher.** Instead of these steps, install Hellmouth from [RecompLauncher](https://recomplauncher.com) (the badge above):
it asks for your disc image, builds the game from it and starts it, and keeps it up to date, and macOS asks nothing about the app. It keeps
the saves (`hdd/E`), `achievements.txt`, `settings.toml`, `logs/` and the built game in a folder named `recompdata` inside the game's
folder, and an update leaves that folder alone.

**`install.sh` is retired.** The old installer (Homebrew, a build in `/Applications`) is replaced by the zip above. The file is still in
the repository for now, untouched; it is not part of a release, and it will be removed.

## Installing it on Windows

You need Windows 10 or 11 (64 bit) and a disc image (.iso) of the USA release made from your own disc (not the European
"Chaos Bleeds", a different game).

1. Download `Hellmouth-<version>-windows-x64.zip` from [Releases](https://github.com/djrobson5/Hellmouth-buffy-recomp/releases/latest)
   and unzip it to a short folder you can write to, such as `C:\Hellmouth`.
2. Run `Buffy.exe`. Windows may say it "protected your PC", because the program isn't signed: choose More info, then Run anyway.
3. Choose your disc image. The first start builds the game from it, which takes a few minutes, once. Then choose Start.

`README.txt` in the folder has the rest: where saves are kept, updating to a new version, and what to do if something goes wrong.

**With RecompLauncher.** Instead of these steps, install Hellmouth from [RecompLauncher](https://recomplauncher.com) (the badge above): it asks
for your disc image, builds the game from it and starts it, and keeps it up to date. It keeps everything the game writes, the saves
(`hdd\E`), `achievements.txt`, `settings.toml`, `logs\` and the built game, in a folder named `recompdata` inside the game's folder, and an
update leaves that folder alone. The launcher's page for the game has the common settings; the game's own menu (F10) has the rest.

## Installing it on Android

You need a 64-bit ARM phone or handheld with Android 11 or later and Vulkan 1.1, and a disc image (.iso) of the USA release stored on the
device itself (not in a cloud folder).

1. Download `Hellmouth-<version>-android-arm64.apk` from [Releases](https://github.com/djrobson5/Hellmouth-buffy-recomp/releases/latest)
   on the device and open it. Android asks you to allow installs from the app you downloaded it with the first time; allow it, then install.
2. Open Buffy and choose your disc image in the file picker. The app reads it where it is, so leave it there.
3. Wait while the first start builds the game on the device (about 4 to 5 minutes on a Retroid Pocket 5, once). If you leave the app,
   the build pauses and carries on when you come back. Then the game starts, and the app offers once to add a home-screen shortcut with
   the game's logo.

Without a controller, the buttons are drawn on the screen: both sticks (they appear where your thumb lands), the face buttons, the
triggers, Black, White, Start and Back, and a menu button in the corner that opens the settings menu. They hide when you use a
controller, and a tap brings them back; their size and opacity are on the menu's Controls page. There is no on-screen D-pad.

Saves, settings and achievements are in `Android/data/org.xboxsdk.t45410012/files`, reachable over USB. Uninstalling the app deletes
them; installing a newer version over it keeps them.

## Building it by hand

```sh
brew install cmake pkgconf ffmpeg sdl3 molten-vk vulkan-headers glslang
git clone https://github.com/djrobson5/Hellmouth-buffy-recomp.git
cd Hellmouth

tools/regen.sh "<path to image.iso>"
sdk/host/build.sh -r . -g generated/game -o build/app -n Buffy
sdk/host/bundle.sh build/app/Buffy build/Buffy.app
open build/Buffy.app
```

`regen.sh` reads your disc to make `assets/` (the game's program, its linker map, the Dock icon and the achievement icons),
builds the recompiler, and recompiles the game into `generated/game`. CMake fetches Zydis and toml++, and `build.sh` fetches
Dear ImGui, so the first build needs a network connection.

The app asks for the disc image at its first start and remembers it, asking again if the file has moved. Its settings, hard
disk and logs go in `~/Library/Application Support/Buffy`. It's signed ad hoc for your own Mac and needs the macOS version it
was built on or later, as Homebrew's libraries do.

To run without the app: `build/app/Buffy "<path to image.iso>"`. The hard disk and log (`hdd/`, `logs/`) then go beside the
executable unless `--saves` or `--log` say otherwise. To change settings there, create `settings.toml` beside it, or name a
file with `--config`, which is filled in with the defaults. Keep the name `Buffy`: the game restarts itself to load a level,
and the restart looks for that name beside the running executable. The window closes and opens again when that happens.

### Cross-building for Windows

It builds the Windows program on a Mac with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), using the `generated/game` that
`tools/regen.sh` made. The program is in two parts. `Buffy.exe` holds the runtime and this port's
own code and none of the game's recompiled code. `Buffy.dll` holds the recompiled game, and the executable compiles it on the player's
PC at the first start, from their own copy of the game (see "The Windows release"). The `game_code_dll` target builds the same DLL
here, with the commands the player's PC will run, as a check; neither it nor anything that holds the game's code may be shared.

```sh
export LLVM_MINGW=<folder of llvm-mingw>
cmake --preset win-x64-mingw
cmake --build out/build/win-x64-mingw                    # Buffy.exe
cmake --build out/build/win-x64-mingw --target game_code_dll   # game_code/Buffy.dll, beside the exe's import library
tools/check_game_code_dll.sh                             # the exe and the DLL link with nothing undefined, and agree; and tools/library_calls.cpp,
                                                         # which uses every library call the recompiler can emit, links against the exe too
tools/sim_first_start.sh                                 # the whole first start, from the disc's files to a checked DLL, in a folder with a
                                                         # space and an accent
```

The first start runs two more programs, which are built for Windows apart from the executable (`tools/`, its own CMake project, which
`tools/regen.sh` already builds for this Mac with `xbe_recomp`):

```sh
cmake --build build/tools --target buffy_config buffy_config_names   # for this machine: the config tool, and the names it binds
(cd tools && cmake --preset win-x64-mingw && cmake --build --preset win-x64-mingw)
    # out/build/win-x64-mingw-tools/: xbe_recomp.exe, buffy_config.exe and sdk_names.txt, beside which buffy_config looks for it
tools/check_config_tool.sh                               # buffy_config against make_config.py on the local assets, byte for byte
```

`buffy_config` is `tools/make_config.py` in C++ (it must write the same file; `tools/regen.sh` still runs the Python), so that the
player's PC can make `config/game.toml` from the `final.map` and `Default.xbe` on their own disc. `make_config.py` found the names of
the SDK's functions the config binds by reading `sdk/runtime`, which the player's PC does not have: `buffy_config --scan-sdk` finds
them at build time, with a program for the build machine (`XBE_HOST_TOOLS`, as the cross build asks), into `sdk_names.txt`. Both
Windows programs are linked `-static` and import only system DLLs (UCRT and `kernel32`), so nothing is installed beside them, and
carry a manifest (`sdk/tools/tool.manifest`) that makes their command lines UTF-8, for a folder with an accented name. That manifest
and the Windows programs are tested only by playing the release on a PC (see "Status").

`XBE_USE_GENERATED` (set by the preset) builds from `generated/game` as it is, rather than running the recompiler, which would
be a Windows program that can't run here. `XBE_GAME_CODE_DLL` (also set by it) builds the game's code as `Buffy.dll` and leaves
it out of the executable; with it off, the code is linked into the executable as on the Mac. On Windows, the `release` preset
(Clang and Ninja) recompiles as `sdk/README.md` describes, with the code in the executable. All of these builds pass
`XBE_RENDER_THREAD=0` and `XBE_RAW_VERTICES=0`, as the Mac build does.

How the two parts meet, in the order a call takes:

- The DLL is compiled as C++ for the mingw target without a C or C++ library (`-nostdinc`, `-nostdinc++`, no default libraries,
  no entry point), against the few stand-in headers in `sdk/runtime/cpu/freestanding`. It links against `Buffy.lib`, the
  executable's import library, and calls what the executable exports: the runtime (`x86_icall`, `x86_kernel`, ...), the functions
  of this port that replace recompiled ones (`X86_FUNC` in `src/game` and `sdk/runtime`), the C++ exception runtime and the C
  library's memory and math calls (`sdk/runtime/cpu/host_exports.def.in`). A recompiled function with no replacement stays in the
  DLL: `X86_WEAK_FUNC` is an `/alternatename` there, so the linker takes the executable's function when it exports one by that
  name and the DLL's own when it does not.
- The executable calls into the DLL through `imports.def` (written by the recompiler beside the code), an import library of
  `__imp__sub_XXXXXXXX` names and `sub_XXXXXXXX` aliases for them, delay loaded: `PrepareGameCode` loads `Buffy.dll` from beside
  the executable by its full path before the first call, and finds the tables (`X86FuncMappings` and the rest) with `GetProcAddress`.
  The DLL's imports name `Buffy.exe`, so the program has to keep that name: `dispatch::Load` checks it first and says so, as Windows' own
  message for a program with another name would only say a module could not be found.
- The DLL binds to the executable by names, so one made for another version of it would load and then call the wrong code. Each DLL
  carries a stamp, `X86GameCodeStamp`: `xbe-game-code abi=<token> image=<hash> symbols=<hash>`. `PrepareGameCode` compares it with the
  text the executable expects (a string in `Buffy.exe`) and refuses a DLL that says anything else, or nothing (exit code 8), as it
  does one that Windows cannot bind because it wants an export this executable lacks. It is computed as follows:
  - `abi=` is `abi` and 32 hex digits of a SHA-1 that CMake computes when it configures, over the compile and link flags and the
    contents of: `cpu/x86_ops.h`, `cpu/x86_context.h`, the `cpu/freestanding` headers, `host_exports.def.in`, the recompiler's
    sources (`sdk/tools/recomp`) and every file in `sdk/runtime/xdk` and `src/game`, the folders that define the functions the
    executable replaces and so exports. That is what the generated code is compiled against and what it can call. The token goes
    to the executable (`game_code_flags.h`) and to the DLL's compile (`-DXBE_GAME_CODE_ABI=<token>`, one of the flags in that file).
    What went into it is in `out/build/win-x64-mingw/game_code/abi_inputs.txt`. It over-includes: an edit to any of those files makes
    a new token, so some updates will have the DLL built again that did not strictly need it. `tools/check_game_code_dll.sh` fails if
    the executable exports a replacement defined outside the two folders.
  - `image=` is the sections hash of the xbe (its code and data without the certificate, `runtime/xbe/image_hash.h`), and
    `symbols=` an FNV-1a of `image_symbols.h`: the names and addresses the executable's replacements bind to, which come from the
    config. The recompiler writes both into `x86_func_mapping.cpp` for the DLL and into `image_symbols.h` for the executable.

  The first start compares the stamp the same way (`gamebuild::CheckDll`, which reads the export from the DLL's bytes, so that
  nothing is loaded or run) to decide whether the DLL it finds is current.
- A C++ exception thrown in the executable unwinds through the DLL's frames: the DLL catches with `catch (...)` and asks the
  executable (`x86_try_resume`) whether it was a resume for that frame, as it can't name the executable's exception type.

### The game's code as a dylib on the Mac (development)

The Mac app can keep the recompiled game out of the executable, as the Windows build does, so that a Mac release can carry none of it and
build it from the player's disc at its first start. This is how the Mac release is made (below). The default build above is unchanged.

```sh
export LLVM_MINGW=<folder of llvm-mingw, built from source: its lld has the Mach-O port>
sdk/host/build.sh -r . -g generated/game -o build/app-dylib -n Buffy --game-code-dylib
tools/check_game_code_dylib.sh                           # the executable and the dylib bind with nothing undefined, and agree; loads it, headless
build/app-dylib/Buffy --check-game-code                  # loads build/app-dylib/build/Buffy.dylib and prints what it holds; no window, no game
```

`--game-code-dylib` builds the executable without the generated code (`-DXBE_GAME_CODE_DLL`, which exports its runtime and the functions
that replace recompiled ones), then `compiler/` (the tools and headers the first start compiles with; here two scripts that run
`$LLVM_MINGW`'s clang and lld) and the dylib itself, from `generated/game`, by the first start's own build code (`game_build.cpp`,
through `tools/first_start_check.cpp --sources`). The compile is the Windows DLL's with `-target arm64-apple-macos13`; the link is
`ld64.lld -dylib -undefined dynamic_lookup`, with no SDK. A Mach-O dylib differs from the DLL in how the executable's replacements win:
a weak definition in the dylib would beat them, so `X86_WEAK_FUNC` defines nothing there and the link gives every function that is not
replaced its name as an alias (`-alias`, from a response file `game_build.cpp` writes from `exports.def` and `compiler/overrides.txt`, the
replacements the built executable defines). A replacement's name stays undefined in the dylib and binds to the executable when it is
loaded; the executable's own calls into the dylib (`X86_EXTERN_FUNC`) go through slots that `dispatch::Load` fills with `dlsym`. The ABI
token is the Windows one's logic (`sdk/cmake/XbeAbi.cmake`), run as `cmake -P sdk/cmake/xbe_abi.cmake` by `build.sh`.

#### No Homebrew: the compiler and the libraries from source (`MAC_DEPS`)

What a Mac release ships, the player's compiler and the libraries the app runs on, is built from source for macOS 13 (Ventura) and later
(arm64), with nothing from Homebrew, by two scripts in `tools/mac/`. They pin each version and commit, are re-run safely (what is built
is skipped), and leave the licences in the output folder (default `~/Projects/toolchains/mac-deps`, outside the repository):

```sh
tools/mac/build_toolchain.sh            # clang + ld64.lld (LLVM 23.1.5, static, no zlib or zstd): bin/clang, bin/ld64.lld
tools/mac/build_libs.sh                 # SDL3, MoltenVK (dylibs), glslang + SPIRV-Tools (static), the Vulkan and SPIR-V headers
MAC_DEPS=~/Projects/toolchains/mac-deps sdk/host/build.sh -r . -g generated/game -o build/app-dylib-deps -n Buffy --game-code-dylib
tools/mac/check_mac_deps.sh build/app-dylib-deps         # minos 13.0, only system libraries and @ names, signed, licences present
tools/mac/check_mac_deps.sh                              # the same for the output folder itself
```

With `MAC_DEPS` set, `build.sh` builds against that folder (no `brew`, no `pkg-config`), for macOS 13.0, and copies `libSDL3.0.dylib` and
`libMoltenVK.dylib` to `<out>/Frameworks`, where the executable's `@executable_path/Frameworks` search path finds them (and `@executable_path/../Frameworks`, which is where they are in the app); glslang and
SPIRV-Tools are linked into it. With `--game-code-dylib`, `compiler/clang` and `compiler/ld64.lld` are copies of the built programs, not
scripts, and `$LLVM_MINGW` is not needed to build. Without `MAC_DEPS` nothing changes: the build is the one with Homebrew's libraries.
`install.sh` and `bundle.sh` still use that build.

#### The Mac release

```sh
export MAC_DEPS=~/Projects/toolchains/mac-deps RECOMPLAUNCHER_GUIDE=<recomplauncher-agent.md>
sdk/host/build.sh -r . -g generated/game -o build/app-dylib-deps -n Buffy --game-code-dylib
tools/package_mac.sh               # out/Hellmouth-<version>-macos-arm64/ and .zip: Buffy.app, recomplauncher.json, README.txt; audited
tools/mac/sim_package_mac.sh       # the zip extracted into a folder with a space and an accent, and played with no window
```

`tools/package_mac.sh` puts the executable, the two libraries (`Contents/Frameworks`), the compiler (`Contents/Resources/compiler`: the first
start looks for it there, `app::AppFolder`), the licences of everything in it (`Contents/Resources/licenses`), the settings list a launcher
can show (`settings.json`, from `--describe-settings`) and a plain icon of its own (`tools/make_app_icon.py`, the Windows exe's "H"; the
game's own icon is made from the player's disc and set at run time) into `Buffy.app`, signs it ad hoc (inner code first, no hardened runtime), and zips it with
`ditto`. `tools/audit_mac_package.py` then checks the folder and the zip's contents: only the allowed files, nothing made from the game, nothing
that names the build machine (the build uses `-ffile-prefix-map` and `-Wl,-S`), arm64 and macOS 13.0 everywhere, the signature. The Mac's
`recomplauncher.json` is `tools/recomplauncher-mac.json.in`, checked by `tools/check_recomplauncher.py` against RecompLauncher's schema and the
program's own `--describe-settings`. `docs/releasing.md` has the release steps.

### The Windows release

What the Windows program does when it starts, and where it keeps things. (Tested on one PC: see "Status".)

**The game.** `--game <disc image or folder>` names the copy of the game to run. Without it the program uses the disc image it
remembers (`<data>\disc_image.txt`, written once a choice has been accepted), else what is in `assets\` beside it, else a file dialog
asks and the choice is remembered. The game must be the release the program was made for: the code is made from the player's own
copy (see below), and another release's would not fit. A launcher's `--no-dialogs` and the game's restart for a level (`--relaunched`)
never ask.

**Where things are kept.** `--data <dir>` (or `RECOMPLAUNCHER_DATA` in the environment) is one folder for everything the game writes:
`settings.toml`, `hdd\` (saves), `logs\`, `Screenshots\`, `shadercache\`, `textures\`, crash dumps, `achievements.txt` and
`disc_image.txt`, the built game code (`build\`, `cache\game-code\`) and the pictures the first start makes from the disc (`achievements\`,
`Buffy.ico`, `Buffy.png`, `pictures.stamp`). It defaults to the folder of the exe, which is where they
were already. `--config`, `--saves`, `--log`, `--textures`, `--shader-cache` and `--screenshots` still name their own places, and what
ships with the exe and is only read (the splash, subtitles, achievement pictures, the compiler folder) stays beside it. Options take
`--name value` or `--name=value`.

**Renderer.** Vulkan is the default on Windows (`[graphics] renderer = 1`), as it is on the Mac: the renderer this port's features were
built on. Direct3D 12 stays selectable, and is used when Vulkan cannot start. Vulkan lacks HDR and the upscalers that Direct3D 12
has.

**The first start.** The game's code is made on the player's PC from their own disc, so a release carries none of it. When
`<data>\build\Buffy.dll` is missing, or its stamp is not the one the executable expects (an update of the program, or another copy
of the game), a window shows the build, which `sdk/runtime/app/game_build.cpp` does and `game_code.cpp` runs:

1. the disc's `Default.xbe` and `final.map`, read with the runtime's own disc reader, are written into `<data>\cache\game-code\`;
2. `compiler\buffy_config.exe` writes `game.toml` from them, and `xbe_recomp.exe` the C++ (about 225 MB), `exports.def` and
   `imports.def`; the image the sources say must be the one the executable was made for;
3. `clang.exe` compiles each of the 129 files, the biggest first, as many at once as the PC has cores and free memory for (a compile
   needs about 250 MB), each into `<name>.obj.tmp` and then `<name>.obj`; an object is kept with a hash of its source, the compile flags
   (the ABI token is one) and the compiler, and reused when those are what they were (the recompiler writes every file again each
   time, so they are compared by content), so a closed window or a failure loses only the files in progress;
4. `lld-link.exe` links them against `compiler\Buffy.lib` into `<data>\build\new\Buffy.dll`, whose stamp is read and must be the
   executable's, and which is then moved to `<data>\build\Buffy.dll`.

**The pictures and the icon.** A release holds no picture from the game either. The first start also makes, from the same disc, the
achievement pictures (`<data>\achievements\<id>.png`: the crops `tools/make_achievement_icons.py` makes, as the same pixels) and the
game's icon (`<data>\Buffy.png`, 256 pixels, and `<data>\Buffy.ico` with 256, 48, 32 and 16: the composition of `tools/make_icon.py`, the
moon and the name over the purple sky, as a full square), by `buffy_config.exe --pictures <levelThumbnails.mtx> <launch_buffy.xpr> <folder>`
(`tools/buffy_config/pictures.cpp`) over the two disc files it extracts (`interfc\levelThumbnails.mtx`, `media\launch_buffy.xpr`) into
`<data>\cache\pictures` while it works. They are not part of the DLL: they have a marker of their own, `<data>\pictures.stamp`, which holds
the version of the recipe (`kPicturesRecipe` in `game_code_recipe.h`; raise it when a pick or the icon's design changes) and is written when
everything is there. So a start whose DLL is current but whose pictures are not made, or were made by an older recipe, makes them, with no
window and in a moment, in a normal start and in `--prepare`; the build makes them after the translation when they are missing. A
`--relaunched` or `--no-dialogs` start makes none. A picture that cannot be made (the disc lacks a file, the tool is gone) is never
what stops a start: `logs\compile.log` gets a line (`pictures: not made: <reason>`, added to the log, not replacing it), no marker is
written, and the next start tries again. The game finds the pictures in the data folder (`achievements.cpp`, before the folder beside the
exe), and sets `Buffy.ico` on its window and the taskbar (`window_icon.cpp`; without it the window keeps the executable's icon).

**The shortcut.** Each normal start (not `--prepare`, `--relaunched`, `--no-dialogs`, or one RecompLauncher made, which sets `RECOMPLAUNCHER=1` and has
shortcuts of its own: the log says `shortcut: not made, RecompLauncher started the game`), once the game's code and the pictures are in place,
makes `Buffy the Vampire Slayer.lnk` beside `Buffy.exe` or brings it up to date (`sdk/runtime/app/shortcut.cpp`, `IShellLinkW` and
`IPersistFile`): target the executable, working folder its folder, icon `<data>\Buffy.ico` (the executable's own icon when the pictures were
not made), and `--data "<folder>"` when the data folder is not the exe's (from `--data` or `RECOMPLAUNCHER_DATA`). A `.lnk` holds absolute paths, so the file is read (never resolved) and written
again when what it holds differs from what the start knows, as it does after the folder was moved; when it already holds the same it is left
alone. It is best effort (none is made for a path of 260 characters or more, or one that starts `\\?\`, which a shortcut cannot hold; a value that cannot be set is not saved): a read only folder or a COM failure is a line in `logs\buffy.log` and the game starts. It writes nothing outside the
folder of the executable (no Desktop, no Start menu), and the audit refuses a `.lnk` in the zip, as it holds the paths of the machine it was
made on.

**The executable's own icon** (what Explorer shows for `Buffy.exe`, and the window's until `Buffy.ico` is there) is not made from the game: it is
a plain letter H in white on dark purple, an original design drawn by `tools/make_exe_icon.py` into `resources/exe_icon.ico`, which is
committed. The game sets it with the CMake variable `XBE_ICON` (root `CMakeLists.txt`), and `sdk/cmake/XbeRecomp.cmake` puts it in the
`.rc` beside the manifest as resource 1 of the icon type (before this the executable had none: `LoadIconW(MAKEINTRESOURCEW(1))` found
nothing). `llvm-readobj --coff-resources out/build/win-x64-mingw/Buffy.exe` lists it: ICON entries 1 to 4 (256, 48, 32, 16) and GROUP_ICON 1.

`logs\compile.log` times each phase, in the style of the tool runs' "exit: ... after N ms": `time: disc read`, `config`, `translate`, `pictures`, `plan`
(what is already built), `compile` (all the files together, with how many were compiled and at how many at once), `link` and `check and
install`, each with its milliseconds, and `time: total` as the last line, also for a build that failed or was stopped (the phases it got to
are there). A start that only makes the pictures adds its own `time: pictures` line.

Then the window offers Start (or A on a controller) and Exit, and to delete the work folder (about 300 MB; keeping it makes a later
rebuild much quicker). Every program runs without a window, below normal priority, in a job object that ends them with the game; their
output and a line for every command and its exit code go to `logs\compile.log`. A failure shows the step, what happened and what to
try (antivirus, a long path) and the last lines of the log. A process started with `--relaunched` (the game restarts itself to load a
level) or `--no-dialogs` never builds, and ends the run (exit 7 or 8) when the DLL is not there or is stale.

**For a launcher.** `Buffy.exe --prepare --game=<path> [--data <dir>] [--clean-work]` builds with no window and no questions, prints
`progress <0 to 1> <what it is doing>` lines on stdout (the fraction counts the compile by bytes of source), exits 0 when `Buffy.dll` is
built and its stamp checks, and otherwise 9 with one line on stderr (`error: <step>: <reason>`) and the details in `logs\compile.log`;
the game is not started and the settings are not read. `--clean-work` deletes the work folder afterwards. The lines go to the
launcher's pipe, or to the console the program was started from.

**RecompLauncher.** The release holds `recomplauncher.json` beside `Buffy.exe`, which [RecompLauncher](https://recomplauncher.com) reads to set the
game up from the player's copy (an `.iso`, or a folder with `Default.xbe`), to start it and to show its settings. The source is
`tools/recomplauncher.json.in`; `tools/package_windows.sh` fills in the release's version and puts the result in the release folder. Setting
up runs `Buffy.exe --prepare --game=<copy> --data <recompdata>` (see "For a launcher"), done when `<recompdata>\build\Buffy.dll` is there;
its `version` is the release's, so a player who set the game up with an older release has it built again, which is quick when the DLL is
current. Play runs `Buffy.exe --game=<copy> --data <recompdata> --no-dialogs`: it needs the copy for as long as the game is played, and a
start by RecompLauncher makes no shortcut (see "The shortcut"). The game starts a new process at each level load and the old one exits,
while RecompLauncher's Stop ends only the process it started, so a start by RecompLauncher (`RECOMPLAUNCHER=1`, and not `--prepare`, `--relaunched`,
`--version` or `--describe-settings`) first runs `Buffy.exe` as a supervisor (`sdk/runtime/app/supervisor.cpp`): the first thing `wWinMain` does, before
the log, the settings or a window, it starts the same executable again with the same command line and `HELLMOUTH_SUPERVISED=1` in the environment, inside
a job object that only it holds, and waits until the last process of the chain has gone, then exits with that process's exit code. Stop ends the supervisor, the job closes, and
Windows ends every game process in it. It keeps `logs\supervisor.log` (its own, not `buffy.log`); if the job or the child cannot be made the game runs in
the one process, as before. The Mac build does the same with a keeper (`sdk/runtime/kernel/keeper.h`, run from the top of `main` in `sdk/host/main.cpp`; the same
starts, and on a Mac also not `--check-game-code`, `--print-paths` or `--title-id`): it runs the game as its child and starts each next instance for it
(`kernel::Relaunch` asks it over a pipe, so that every instance is the keeper's child as the first is, and not a child of the one before it, which
is what macOS listed as an app of its own and kept in the Dock; that this works is for a play test to show), and when it is killed a pipe it holds closes and every game process ends within a moment; when the
last one has gone it exits with that one's exit code, or 128 plus its signal. It never loads SDL or shows a window or a Dock icon, and keeps
`logs/supervisor.log`. Outside RecompLauncher a Mac start is as it was (Launch Services opens each next instance). It lists `<recompdata>\hdd\E` (the Xbox's user data partition: the saved
games, under `UDATA\45410012`, and the game's own options in `TDATA`) and `achievements.txt` as the saves, leaving out `hdd\Z`, the game's cache
partition, which holds about 115 MB of the disc's files. Its settings are keys of `settings.toml` that the Vulkan renderer (the default) acts on, and its
`exit_codes` put the game's exit codes (2 to 10, in `app.h`) in words. It has no `game.dumps`: no checksum of the disc has been verified against Redump. The packaged
file is checked: `tools/check_recomplauncher.py` checks it against RecompLauncher's JSON schema (RecompLauncher's developer guide
holds it, and `RECOMPLAUNCHER_GUIDE` says where the guide is; the schema is not kept here) and against `settings_list.cpp`, `app.h` and
`main.cpp` (the keys, the values the game reads, its defaults, the options it takes), and `package_windows.sh` runs it. It has not been tried in
RecompLauncher itself yet.

**The release folder.** `tools/package_windows.sh` assembles `out/Hellmouth-<version>-windows-x64/` and its zip from the cross builds
(the commands are at the top of the script). It holds no file made from the game, and `tools/audit_windows_package.py`, which the
script runs, fails if it does: the files must be exactly the allowed ones (listed with their sizes), and none may hold a piece of the
code of the DLL the build made, of the game's `Default.xbe` or of the generated C++, nor a header other than the one the ABI token was
computed from, nor the name of the machine or user that built it (the toolchain used here carries the paths it was built in, in its
libraries' debug information; the script makes each a same length neutral path in the copies, and says how many). A player unzips
it anywhere they can write to:

```
Buffy.exe  README.txt  LICENSE  THIRD_PARTY.txt  recomplauncher.json  licenses\
compiler\clang.exe lld-link.exe libLLVM-23.dll libclang-cpp.dll libc++.dll libunwind.dll   (LLVM 23, from llvm-mingw)
compiler\xbe_recomp.exe buffy_config.exe sdk_names.txt                                       (this project's, built by tools/)
compiler\Buffy.lib  include\cpu\  include\freestanding\  xdk\4432\layout.toml  LLVM-LICENSE.txt
```

**Checks** (all on the Mac): `tools/sim_first_start.sh` unpacks the zip into a folder with a space and an accent, puts this Mac's
`clang`, `lld`, `xbe_recomp` and `buffy_config` in it under the names the zip gives them, and runs the first start's own build code
(`game_build.cpp`, with a POSIX runner in `tools/first_start_check.cpp` in place of the Windows one) over it, reading the disc image
through `kernel::Disc`: a first build, a current DLL, a deleted DLL, a build stopped and carried on, an update (a new ABI token), a
damaged DLL, the failures a player would meet, a data folder of its own with the compiler folder read only, and the game from a folder;
and the pictures: made by the first start in the data folder (the achievement pictures pixel for pixel the Python script's, the icon file
whole), made on their own with a current DLL, made again by a newer recipe, and a failure of them (a disc without the files, a tool that
fails or is gone) that leaves the start as it was but for a line in the log. `tools/check_config_tool.sh` runs `--pictures` too, on the
disc image. What cannot be checked there, and is checked only by playing the release on a PC: the Windows programs themselves, `CreateProcess` and the job object, the
window, the file dialog, the console output of `--prepare`, loading the DLL, loading `Buffy.ico` as the window's icon, and the game.

## Achievements

The original game has no achievements, so Hellmouth adds 28: one for each boss, plus kills (three of them with particular weapons), secrets, finishing the game on
Hard, and a few jokes. They are part of the game and need nothing else installed.

- **When you earn one,** a note appears in the bottom right corner for six seconds, with a picture cut from your own disc.
  `[achievements] notify = false` in the settings file turns the note off. The Game page of the in-game menu has a "Show a test note" button right
  under that setting: it shows the same note with nothing earned, saved or sent, to check that it shows. When RecompLauncher shows its own
  pop-up the game's note stays hidden, except on a Mac with the game full screen (RecompLauncher's Big Picture mode), where its pop-up can't be
  seen over the game: there the game shows its own. The log says which it was (`achievements: earned ..., <why>`).
- **The list** is on the Achievements page of the in-game menu: press F10 (fn+F10 on a Mac keyboard), then Q and E (or Page Up
  and Page Down), a controller's shoulder buttons, or click the page's name. Descriptions name places rather than bosses, so it's safe to
  read, and it shows what each is worth and the time you earned it; for the kill achievements that count something (100, 250 and 500
  enemies, 20 pole kills, 5 crossbow kills) it shows the count so far, such as "82 / 100", until you earn it.
- **Your progress** is a plain text file, `~/Library/Application Support/Buffy/logs/achievements.txt` for the app, or
  `achievements.txt` beside the executable when it's run on its own.
- **In RecompLauncher** the game supports Recomp Achievements: what you earn here is sent to the launcher too (`tools/recomp-achievements.json` is its list).
- **The rules:** cheats don't disqualify you, existing saves earn nothing, and only kills credited to Buffy count. Games begun at a
  later level with Level Select have a rule of their own: see Extras.

No picture is shown before it's earned, as some show a boss. To use a different picture, edit `PICKS` in
`tools/make_achievement_icons.py` and run it on your disc, then build and bundle again. The list is in
`src/common/game_info.cpp`, and what earns each one is in `src/game/achievements.cpp`.

## Extras

Hellmouth adds three things to the game's own Extras menu, in the game's own style:

- **Arenas.** Arena 1 to 4, which the original game kept hidden until a cheat code, are always listed, and Arena 1 (Hard) to
  Arena 4 (Hard) start the harder versions. The original cheat codes still work.
- **Level Select.** The levels you have reached, in the game's order, with the game's own pictures of them. A level counts as
  reached once you've begun it in this version, or once any saved game you already had reached it. Choosing one goes through the game's New Game
  screens (the Start Game confirmation, then the difficulty) and starts a new saved game at that level. Your other saves are left
  alone, and the new one counts towards the game's limit of ten.
- **Secrets in the lists.** Each level in Level Select, and in Load Game's Select Checkpoint list, shows after its name the most secrets you
  have found there out of how many it has: "Spanish Mission, Canyon  1/1". It is the best over all your games, the same number in both
  lists (the game's saves keep no count of their own), counted from the version that started recording them. A level with no secrets shows
  no count, and a long name is shortened so that the count stays. The totals are read from the game's own level list.
- **Achievements in a Level Select game.** Bosses, kills and secrets count as they do in any game. Finishing the game and finishing it
  on Hard need a game that went through every chapter from the first level, and "Not Today" needs its chapter played from the
  start, in that game. A save of a Level Select game is held to the same rule when it's loaded later. A Level Select game that
  starts at the first level is a whole game, and earns them.

## Playing

Keys, by default: WASD moves, Enter or left click is A, Left Ctrl or Backspace is B, Q is X, right click is Y, Esc is Start.
`sdk/runtime/core/keys.h` has the rest. The F10 menu changes them (Controls, Keyboard and mouse: click a key, then press the new one; `+` adds a
key, `×` takes one away; F6, F7, F8, `[`, `]`, `\` and `'` below are not offered), and so does `[keyboard]` in the settings file. Controllers come through SDL.

| Key (with fn on a Mac keyboard) | What it does |
|---|---|
| F10, or both stick clicks | Open the settings menu and pause the game. F10, Esc or B goes back |
| F6 | 120 frames a second, until the game is closed |
| F7 | Show or hide the frame rate |
| F8 | Turn texture packs off and on |
| `\` | Save a PNG of the picture, without the menu or the bars, in `Screenshots` beside the game |
| `[` | Turn sharpening off and on |
| `'` | Turn contact shading off and on, when it is set on (Vulkan renderer) |
| `]` | Step through the colour looks |

The menu holds the settings that take effect at once, and saves them on closing. It has Picture, Controls, Game, Achievements and Guide pages, in green on black
with the game's picture beside its title, a side panel that says what the setting under the cursor does, and the buttons to press along the bottom (a
controller's after you last used one, the keyboard's after a key or the mouse). Click a row to select it and again to change it, drag a slider, scroll the list with the wheel or the MORE marks, click a key
to change it and its × to take it away; Enter or A selects, Esc or B goes back, X or Delete takes a key away, Y quits the game. It fades in and out in a sixth of a second, over the
game, which stands still while it is up. The Guide page holds Phunk King's guide and walkthrough, a level at a time with each level's secrets
in a box: ↑↓, the right stick, the wheel or LT/RT scroll, ←→ move between parts, X opens the contents, and it opens where you left off. The frame rate counter reads 0 while the game
stands still, and movies show their own rate of about 30.

## Settings

Everything below goes in `settings.toml`, in `~/Library/Application Support/Buffy` for the app. Enhancements are off by default,
except where it says otherwise.

- `[display] mode = "fullscreen"` uses macOS's own full screen at the desktop's resolution. `[display] show_fps = true` puts the
  frame rate in the window's title.
- `[graphics] widescreen` (on by default), or the menu's "Widescreen correction" (F10, on Windows too), shows levels at 16:9 with
  more of the scene at the sides, and the HUD and text in proportion. The front end and movies stay 4:3 with bars. A screen
  narrower than 3:2 keeps the 4:3 picture. `false` keeps the original 4:3 everywhere. On a Mac the default window is 1280x720. A
  settings file that already says `widescreen = false` keeps it off.
- `[graphics] hud_edges` (on by default), or the menu's "HUD at the screen edges" (F10), with widescreen: each part of the in-level
  HUD (the health bars, the weapon panel, the enemy's bar) that sits in the left part of the 4:3 picture goes to the left edge of the
  wide picture, one in the right part to the right edge, keeping its shape and its distance from that edge. A part that reaches across
  the middle, the tips box, subtitles, dialogue and the pause menu stay in the middle. `false` keeps the whole HUD in the middle, as
  before. It changes at once, and does nothing without widescreen, in the front end or in movies. A part of the HUD is placed by what
  it drew in the frames before, so one that has just appeared is in the middle for its first frame. The log says where each part was
  put (`widescreen: HUD ...`).
- `[display] high_frame_rate = true`, or the menu's "120 frames a second", runs at 120 on a screen that shows 120. Game speed
  holds. Characters' positions still step at 60 a second, as the game is built that way; the camera and everything else update
  on every frame. Movies keep their own rate.
- `[graphics] brightness` (0.5 to 2, 1 by default) is a curve over the picture, on top of the game's own Brightness slider.
- `[gameplay] mid_level_checkpoints` (on by default) keeps a copy of the game in memory about every minute of a level. When you die
  and choose Resurrect, the game goes back to a recent copy instead of loading the level again from its start. It is read when a level
  begins; `false` gives the game's own reload. Load Game and the saved games are untouched, and nothing is shown when a copy is taken
  or used. See "Mid-level checkpoints" below.
- `[gameplay] secret_hint` (off by default), or the menu's "Secret hint on the pause screen" (F10, Game page, under Mid-level checkpoints), adds lines
  to the pause screen under "Secrets Found: 1/3": how many are left in the level and which way the nearest one is from where Buffy stands and faces
  ("2 left here", "nearest ahead-left"): ahead, behind, left, right or between, with "above" or "below" when it is on another floor, "right here"
  when she is next to it. Never a distance. Some crystals are hidden until something happens in the level; those are counted but not pointed to
  ("1 more appears after something happens"), and when the game's count is complete it says "All secrets found here". Where each secret is comes
  from the level as it loads, by following the game's own links from each secret's counter to the thing that sets it off; nothing is stored or
  shipped. It is a straight line, so a secret behind a wall or on another floor can be near and far to walk. It changes at once; the menu and the
  settings file have it and the launcher does not. The log's `secrets:` lines list what the level held when it loaded.
- `[gameplay] secret_arrow` (off by default), or the menu's "Secret arrow" (same page), draws a small arrow at the edge of the screen (the picture's own
  edge in a wide frame, not the 4:3 part, wherever "HUD at the screen edges" puts the rest) pointing the way to the nearest secret not found yet, as a
  compass over the ground: up on the screen is where the camera looks. It fades away as Buffy gets close, skips a secret that is still hidden, and
  stops when the game's own count says all are found. It is not drawn in cutscenes, in the pause menu, or whenever the game hides its own HUD. It is
  drawn by the game's own 2D calls, so it is in both renderers and in screenshots. Changes at once; the menu and the settings file have it and the
  launcher does not.
- `[audio] speakers` is `"auto"` (the default), `"stereo"`, `"5.1"` or, on a Mac, `"headphones"`. In 5.1 the sounds that come from a place in the
  game move between the front and back speakers as they did on the Xbox in surround, and music stays in front; auto uses 5.1 when the
  sound output has 6 or more channels (on Windows a headset with Windows Sonic for Headphones or Dolby Atmos on reports 8, so auto picks 5.1
  there and Windows places it around you). The menu and the launcher have it on Windows and the Mac. `"headphones"` (the Mac menu's "Spatial
  headphones", also in its launcher) plays that 5.1 mix through Apple's spatial audio renderer for headphones and AirPods, so the sounds come
  from around you; auto never picks it, and Windows does not offer it (a settings file that says it there plays stereo). It changes while you
  play. The log's `audio: speakers` line says what is playing and why.
- `[audio] volume` (0 to 200, 100 by default) is the whole game's sound, set in the menu (F10) or the launcher. 100 is the game as it plays; below it
  the sound is plainly quieter, and above it louder (for quiet speakers or headphones) through a soft limiter that leaves sound up to 80% of the
  loudest the output can play as it is and bends the rest, so a boost does not crackle. It covers everything you hear, the menu's sounds too, and
  changes while you play. The log's `audio: volume` line says the volume when it is not 100, and each time it changes.
- `[audio] enemies_volume`, `grunts_volume`, `footsteps_volume`, `water_volume`, `animals_volume` and `ambience_volume` (0 to 100, in steps of 10, 100 by
  default) are the menu's (F10, Game page, right under Volume) "Enemies", "Buffy's grunts", "Footsteps & cloth", "Water", "Animals" and "Ambience". Each
  turns down one kind of sound and leaves the rest as it is: weapons and hits, the interface, the story's spoken lines and the music are never touched
  (Ambience is the room tones, wind and weather, fires, crowds and doors). 100 is the game as it plays, bit for bit; 0 silences that kind. They are
  on top of the game's own Effects, Voice and Music volumes and of Volume above (Buffy's grunts, which the game plays as voice, follow the game's
  Voice volume and this one both), and change while you play. They are in the menu and the settings file only: the launcher does not list them. The
  log's `sound groups` lines (a debug build) say how many sounds of each kind a level has started.
- `[audio] menu_sounds` (on by default), or the menu's "Menu sounds" (F10, on the Game page), gives the F10 menu small sounds of its own as you move
  around it, change a setting, open and close it. The program makes them itself (there are no sound files), at one quiet level, and plays them over the
  game's sound, so the closing sound is heard as the game goes on. `false` keeps the menu silent.
- `[graphics] renderer = 0` uses the software renderer, at a few pictures a second. The game also falls back on it if MoltenVK
  can't start.

The menu's picture settings:

- **SMAA** smooths jagged edges at little cost. **Sharpening** (0 to 100) also sharpens the HUD's pictures. **Colour look** and
  **Look strength** grade the picture. All three change the picture at once, screenshots included, and leave movies' pictures
  alone, apart from the colour look.
- **Contact shading** (off by default; Vulkan renderer only, so it does nothing with Direct3D 12) darkens the 3D scene a little
  where surfaces meet: the foot of a wall, under a crate, around a character's feet. Its reach is short, about 30 cm (12 of the
  game's units, a fifth of Buffy's height), so it adds depth and does not shade whole rooms. **Contact shading strength** (0 to
  100, 50 by default) is how dark it is at its darkest. The sky and far scenery are left alone, and the menus, the HUD and movies
  are not touched. `'` turns it off and on to compare. It takes effect at once, screenshots included.
- **Longer shadow distance** (off by default; both renderers) draws the shadows of characters other than Buffy up to about 25 metres
  (1000 of the game's units) from the camera. The game draws them only within about 9 metres (350 units), so an enemy
  gets its shadow as you come close. It takes effect within a moment (the game works out each character's light in turn, so a shadow
  can take a few frames to appear), and each character it adds costs a little more drawing: four volumes and one more pass of the
  game's shadow code.
- **Soft shadow edges** (off by default; Vulkan renderer only, so it does nothing with Direct3D 12) blurs the edge of the shadows of the
  characters a little. The game draws a shadow with the stencil buffer, so its edge is the hard line of a pixel being in or out, with steps
  along a slope. With this on the edge goes from shadow to light over a few pixels (about 1 per cent of the picture's height), and the shadow
  stays as dark inside and as clear in shape as the game made it. The blur is weighted by depth, so that it should not cross the edge of what
  the shadow falls on (a wall in front of a shadowed floor keeps its own edge); that and the look of the edge are for a test in a window. It
  takes effect at once, screenshots included, and works with the longer shadow distance.
- **Original texture softness** draws the 3D textures at the detail the Xbox showed at 480 lines, and leaves 2D alone.
- **Fill in missing mipmaps** is on by default. Many ground and wall textures, mostly the 256 by 256 ones, have no smaller copies
  for distance, so far ground shimmers and crawls as you move. This makes the copies when the texture loads. It leaves the menus, the
  HUD and the text alone, and it takes effect at once.
- **Smooth menus and HUD** upscales the 2D pictures the game reads unfiltered. It's on by default and subtle here: the HUD and
  button icons change, while the text is filtered already.

### Mid-level checkpoints

The game reloads a level from its start when Buffy dies. With `[gameplay] mid_level_checkpoints` on, Hellmouth keeps the last two
copies of the whole game in memory, taken about a minute apart (a copy is about 66 MB, so about 130 MB for the pair, freed when
the level ends). Resurrect on the death screen then goes back to the newer copy, or to the older one when the death came within
10 seconds of the last rewind, so dying again at once doesn't loop. A copy is only taken when it is safe: Buffy alive, on the ground and
standing, walking or running, not hurt in the last 3 seconds, and no menu, cutscene, talk scene or movie up. The copy due after a minute
waits for the first safe moment. If there is no copy yet, or it can't be restored, the game reloads the level as it always did.

Deaths still count, and the achievements keep their progress through a rewind: nothing is taken back, so a kill made again after going
back counts again (secrets are counted once a level, as before). A rewind shows no note.

### Texture packs

PNG or DDS files at any size go in their own folder under `textures/replace` beside the game
(`~/Library/Application Support/Buffy/textures/replace` for the app), read when the game or a level starts. Each file's name ends
in the texture's size and hash, as `hud_256x64_0123456789abcdef.png`. The menu's "Save game textures" writes every texture the game
uses to `textures/dump` under those names, and the log says which ones are 2D. Cube and volume textures and linear ones can't be
replaced.

### For testing

`SCRIPT=<file>` presses buttons on a virtual controller (see `sdk/host/script_pad.cpp`), `FPS=N` overrides the 60 frames a second,
`FPS_LOG=1` logs the frame rate, `AUDIO_LOG=1` logs how loud the sound is each second, `AUDIO_DUMP=<file.wav>` writes what the Mac
host sends to the sound device (a 32 bit float WAV with 2 or 6 channels, one more file for each speaker mode and each restarted instance; in Spatial headphones the 2 channels after the spatial mixer),
`DSOUND_STATS=1` logs what the mixer plays every 2 seconds (with the loudness of each output channel in dB), and `REF=N` shows every Nth frame with the
software renderer (6 by default). `HELLMOUTH_ALL_LEVELS=1` lists every level in Extras › Level Select, reached or not, to test a
level on a machine without saves. With it, `HELLMOUTH_TEST_FOUND=m00_spanishmission_1=1,m03_cemetery_1=2` stands in for the secrets found in those
levels in the two lists (it changes only their text, and the headless harness keeps no counters). `MTL_HUD_ENABLED=1` shows Apple's fuller overlay of frame times, GPU time and memory.

To run with no window:

```sh
sdk/harness/build.sh -r . -g generated/game -o build/harness -n Buffy
mkdir -p runs/test && cd runs/test
REF=30 FPS=30 ../../build/harness/Buffy "<path to image.iso>"
```

Frames land in `cap/` as `.tga` files and the log in `logs/`, under the folder it's run from. `sdk/harness/README.md` lists the
other settings, including pad scripts.

## Layout

| Path | What it is |
|---|---|
| `sdk/` | The recompiler and runtime, from Athelas (see Credits), with changes for this game: `docs/sdk-changes.md` |
| `sdk/host/` | The macOS program: window, events and sound |
| `sdk/xdk/4432/layout.toml` | This XDK's data layouts, each value with the instruction that proves it |
| `src/` | The game's side of the port: the achievement list, the hooks, widescreen, the Extras additions |
| `install.sh` | The old installer (Homebrew), retired: the Mac release is a zip with `Buffy.app` |
| `resources/` | `exe_icon.ico`: `Buffy.exe`'s own icon, drawn by `tools/make_exe_icon.py` |
| `tools/` | `regen.sh`; `make_config.py` writes the recompiler's input, and `buffy_config/` (C++) does the same for the Windows first start, checked against it by `check_config_tool.sh`, and also makes the achievement pictures and the icon from the disc (`--pictures`; `make_achievement_icons.py` and `make_icon.py` are the Mac's, and `compare_pngs.py` and `check_ico.py` check the C++ against them); `disasm.py` disassembles by name; `coverage.py` reports what the game calls in the libraries; `check_game_code_dll.sh` (with `library_calls.cpp`) and `sim_first_start.sh` (with `first_start_check.cpp`) check the Windows build, and `check_game_code_dylib.sh` the Mac build with the game's code in a dylib, `check_describe_settings.sh` holds the game's declared settings to `describe-settings.json`, `gates.sh` runs all of these checks, and Greenlight's own (`sdk/tools/gates_sdk.sh`), in one go after a change (and `release.sh` runs it before a release), and `package_windows.sh` (with `audit_windows_package.py` and `windows_player_readme.txt`) assembles and audits its release (see "Cross-building for Windows" and "The Windows release"); `package_mac.sh` (with `audit_mac_package.py`, `mac_player_readme.txt`, `make_app_icon.py`, `recomplauncher-mac.json.in` and `mac/sim_package_mac.sh`) does the same for the Mac release (see "The Mac release") |
| `docs/xdk-4432.md` | How this game differs from what the SDK expected, and the evidence |
| `assets/`, `config/game.toml`, `generated/`, `build/` | Not in the repository: the game's files, what's derived from them, and build output |

## Credits

Made by Dustin Robson. Hellmouth stands on other people's work, and they deserve the thanks.

**The game.** [The Collective](https://en.wikipedia.org/wiki/The_Collective_(company)) made it, and Fox Interactive and Electronic
Arts published it. The achievement names borrow from the show's episode titles and lines.

**The recompilation work this port is built on:**

- [Athelas](https://github.com/Shagg88/Athelas) by Shagg: the SDK here is copied from its Xbox ports, including the achievement
  system Hellmouth's list runs on.
- [XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) by TGP482, with Joshhhuaaa: the tool for statically recompiling
  original Xbox games, first made for [Splinter Cell: Double Agent](https://github.com/TGP482/SCDoubleAgent-XBERecomp). Hellmouth
  wouldn't exist without it.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by hedge-dev: XboxXBERecomp follows its overridable function layout and
  instruction hooks.

**The guide.** The Guide page holds the guide and walkthrough by Phunk King (Dave Frasier), version 1.3 of September 16, 2002,
from GameFAQs: thank you. `assets/guide/guide.md` is its text in the page's Markdown.

**References for how the Xbox behaves.** No emulator code is used:
[xemu](https://github.com/xemu-project/xemu), [Cxbx-Reloaded](https://github.com/Cxbx-Reloaded/Cxbx-Reloaded) and
[XbSymbolDatabase](https://github.com/Cxbx-Reloaded/XbSymbolDatabase).

**Open-source projects it uses:**

| Project | What for | Licence |
|---|---|---|
| [MoltenVK](https://github.com/KhronosGroup/MoltenVK) | Vulkan on Metal | Apache 2.0 |
| [SDL](https://github.com/libsdl-org/SDL) | Window, sound, input and controllers | zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut | The settings menu and achievement notes | MIT |
| [Zydis](https://github.com/zyantific/zydis) | Decoding x86 instructions in the recompiler | MIT |
| [toml++](https://github.com/marzer/tomlplusplus) by Mark Gillard | Config and settings files | MIT |
| [glslang](https://github.com/KhronosGroup/glslang) and [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | Compiling shaders | Their own, mostly BSD-style and Apache 2.0 |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | The Vulkan API | Apache 2.0 or MIT |
| [SMAA](https://github.com/iryoku/smaa) by Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez | Anti-aliasing | MIT |
| [stb](https://github.com/nothings/stb) by Sean Barrett | Reading and writing PNG files | MIT or public domain |
| [Liberation Fonts](https://github.com/liberationfonts/liberation-fonts) | The achievement notes' and subtitles' font | SIL OFL 1.1 |
| [Exo 2](https://github.com/googlefonts/Exo-2.0) and [Share Tech Mono](https://fonts.google.com/specimen/Share+Tech+Mono) | The menu's fonts | SIL OFL 1.1 |
| [FFmpeg](https://ffmpeg.org) | Making the Dock icon, as a command-line tool | LGPL/GPL |
| [Homebrew](https://brew.sh) | Installing the libraries | BSD 2-clause |

The SDK also keeps NVIDIA [Streamline](https://github.com/NVIDIA-RTX/Streamline) and AMD
[FidelityFX](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) headers (MIT) for its Windows renderer. They aren't used on
the Mac.

## Licence

Hellmouth's own code is under the MIT licence: `LICENSE`. `sdk/` comes from MIT-licensed projects: `sdk/LICENSE` and
`sdk/ATHELAS-LICENSE`. Third-party code keeps its own licence: `sdk/THIRD_PARTY.txt`, `sdk/licenses/` and the licence files beside
that code. None of this covers the game or the screenshots of it in `docs/screenshots/`, which belong to the game's owners.
