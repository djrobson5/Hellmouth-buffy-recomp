# Changes to the SDK

`sdk/` is a copy of `ports/fellowship/fotrxbox/sdk` from [Athelas](https://github.com/Shagg88/Athelas) by Shagg, commit
aefcfe2, itself a fork of [XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) by TGP482. Both are MIT licensed:
`sdk/LICENSE` and `sdk/ATHELAS-LICENSE`.

What this port changed:

- `sdk/xdk/4432/layout.toml`: new.
- `sdk/cmake/XbeRecomp.cmake`: `XBE_USE_GENERATED` builds from the existing `generated/<dir>` with no recompile step and no tool targets, for a
  cross build to Windows from a Mac. The game's `CMakeLists.txt` and `CMakePresets.json` (`win-x64-mingw`) are at the top of the repository.
- The recompiled code in a DLL, for the Windows build, from [XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp) commit 42563979
  ("Game code builds into a DLL the first start compiles", with 90bccea3), changed to build for the mingw ABI with llvm-mingw
  rather than MSVC's. The executable holds none of the game's code, so it can be shared, and the DLL is compiled from the
  player's own xbe. What changed here:
  - `sdk/runtime/cpu/x86_ops.h`: `X86_GAME_CODE` (the DLL's compile) and `XBE_GAME_CODE_DLL` (the executable it belongs to) make
    `X86_HOST_API` and `X86_FUNC` import and export, and `X86_WEAK_FUNC` an `/alternatename` in the DLL. `X86_CATCH_RESUME` is the
    catch that generated functions end with: by type as before (the same machine code on macOS), and in the DLL a `catch (...)`
    that asks `x86_try_resume`. `X86_TRACED_FUNC` makes a plain function and a weak alias of it.
  - `sdk/runtime/cpu/dispatch.cpp`: `dispatch::Load` (the DLL's tables, by name), `EntryPoint` and `InCode` for the callers that read
    `X86CodeBase`, `X86CodeEnd` and `X86EntryPoint` (`kernel/boot.cpp`, `xdk/d3d8.cpp`), and `x86_try_resume`, with the resume that
    `x86_icall` threw kept per thread. The exception that reaches it must be an `X86Resume`, so another one passing through the
    DLL's frames is rethrown. `x86_context.h` declares the tables `extern "C"`.
  - `sdk/runtime/cpu/libc_exports.cpp`, `host_exports.def.in`: the executable's exports that are not its own API: the C++ exception
    runtime and wrappers for the C library calls the DLL leaves undefined (an upstream list adapted to what this code calls), and
    for every call the recompiler can write for any game (`remainder` for FPREM1, `___chkstk_ms` for a frame over 4 KB), which
    `tools/library_calls.cpp` uses in a synthetic compile and link that `tools/check_game_code_dll.sh` runs, with no game data.
  - `sdk/runtime/cpu/freestanding/`: stand-ins for `<cstdint>`, `<cstring>`, `<cmath>`, `<limits>` and `<type_traits>`, for the
    compile without a C++ library.
  - `sdk/runtime/app/game_code.cpp`, `game_build.cpp`/`.h`, `game_code_recipe.h`, `pe_export.h`, `app.h`, `main.cpp`: the first start
    builds the DLL on the player's PC from their own disc (adapted from the same upstream commit's `game_code.cpp`, which started
    clang and lld and showed a progress window; here the steps are split from the Windows). `game_build.cpp` is the build: the disc's
    `Default.xbe` and `final.map`, `buffy_config`, `xbe_recomp`, a compile of each file (biggest first, as many at once as there is
    memory and cores for, each into a `.tmp` and then its name, kept with a hash of source, flags and compiler and reused by content
    because the recompiler rewrites every file), `lld-link`, the stamp read from the new DLL, the move into `<data>\build`, progress
    by bytes of source, and the failures with their step, hint and the log. It uses no Windows or runtime calls and starts programs
    through a `Runner`, so `tools/first_start_check.cpp` runs it on a Mac over the release's folders with a POSIX one. `pe_export.h`
    reads an exported string from a PE file's bytes (the stamp, without loading anything). `game_code.cpp` is the Windows side: the
    runner (`CreateProcessW`, no window, below normal priority, a kill-on-close job, one `compile.log`), the GDI progress window
    (Start / Exit, a delete box for the work folder, controller support through `input::HeldOnAnyController`), the build lock and
    the failure box. `PrepareGameCode` loads `<data>\build\<IMAGE_LIBRARY>` when its stamp is current and builds it when not (a
    relaunched or `--no-dialogs` run never builds: it ends with `kExitNoGameCode` or `kExitStaleGameCode`). `Sha1` is public.
  - `sdk/runtime/app/main.cpp`, `app.h`, `settings.cpp`, `achievements.cpp`, `gpu/d3d12.cpp`, `system_info.cpp`; `sdk/host/main.cpp` and
    `sdk/harness/app_headless.cpp`: `app::DataDir` (`--data`, `RECOMPLAUNCHER_DATA`, else the folder of the exe) is where the settings
    file, hard disk, logs, screenshots, shader cache, texture packs, crash dumps and `achievements.txt` go, so one folder holds all that
    a game writes; the explicit options still win and the default layout is the one it was. The Mac host and the harness define it as
    the exe's folder. Options take `--name=value` as well as `--name value`; `--prepare`, `--relaunched` and `--clean-work` are
    new. `PrintOut`/`PrintErr` write to a launcher's pipe or the parent's console from a GUI program.
  - `sdk/runtime/app/supervisor.cpp`, `supervisor_args.h`, `main.cpp`, `app.h` (`app::Supervise`, Windows): a start by RecompLauncher
    (`RECOMPLAUNCHER=1`, a normal play start) runs the game as a child of the same executable inside a job object (kill on close, a completion
    port) that only the first process holds, and ends with the code of the last process of the chain: `kernel::Relaunch` starts a new
    process at each level load, and a launcher's Stop kills only the process it started. `HELLMOUTH_SUPERVISED` marks the child; `--prepare`,
    `--relaunched`, `--version` and `--describe-settings` are never supervised. The decision is in `supervisor_args.h` (no Windows code), checked on a
    Mac by `tools/supervisor_args_check.cpp` from `tools/sim_first_start.sh`.
  - `sdk/runtime/kernel/keeper.{h,cpp}`, `sdk/host/main.cpp`, `kernel/boot.cpp` (`kernel::Relaunch`), `supervisor_args.h` (a Mac): the same for a Mac,
    as a keeper that runs the game as its child, starts each next instance for it over a pipe (so every instance is the keeper's child, as
    Launch Services' and a process's own start of the next were not good enough for), and ends every game process when it is killed (a pipe
    only it holds the write end of). `HELLMOUTH_SUPERVISED` holds the three pipes' descriptors; one-shot modes also include `--check-game-code`,
    `--print-paths` and `--title-id`. Checked without a game or a window by `tools/mac/keeper_check.{cpp,sh}`.
  - `sdk/runtime/app/game_choice.cpp`, `game_files.cpp`: `ChooseGame` (Windows) picks the game as the Mac app does: `--game`, else
    the image remembered in `<data>\disc_image.txt` (kept only once accepted), else `assets`, else `IFileOpenDialog`. `FindGame` is
    split, so `FindGameFrom` can try a place without ending the run; with `XBE_GAME_CODE_DLL` another release is refused.
  - `sdk/runtime/app/settings.cpp`, `settings_list.cpp`: `[graphics] renderer` defaults to Vulkan on Windows too (Direct3D 12 stays
    selectable and is used when Vulkan cannot start); the Windows help says what Vulkan lacks.
  - `sdk/runtime/core/input.cpp`: `HeldOnAnyController` (the face buttons, as XInput's masks) for the first start's window, and `Init`
    can be called twice.
  - `sdk/runtime/core/input.cpp`: the rumble log line comes for the first effect and then at most every 10 s, with the number of
    effects since the last line and the strongest, instead of once a session.
  - `sdk/runtime/xdk/dsound.cpp`: a buffer or stream created with no mix bins gets the ones the XDK's DSOUND picks (`DefaultBins`), so
    a 3D voice sends to the I3DL2 reverb; before, Buffy's reverb never got any sound.
  - `sdk/runtime/xdk/dsound.cpp`, `audio/audio.h`: the mixer renders 2 or 6 interleaved channels (the output's choice, passed to the mixer on each
    call); with 2 it is the mix it was. With 6 (front left and right, centre, LFE, back left and right) a voice's speaker bins 0 to 5 play on their own
    speakers and a 3D voice's left and right gains are shared between the front and back pair by its direction; the reverb's wet signal goes
    to both pairs at 0.707.
  - `sdk/runtime/audio/surround.h` (new): the front and back gains of a direction, from the XDK's `CFullHrtfSource::CalcFrontRearGains`, and the six
    speaker gains; `sdk/tools/checks/surround_check.cpp` runs them (`sdk/tools/checks/check_surround.sh`, from `tools/gates.sh`).
  - `sdk/runtime/audio/surround.h`: `ChooseSpeakers`, the speaker mode from `[audio] speakers` and the device's channels (auto: 5.1 from 6 channels up).
  - `sdk/runtime/app/app.h`, `settings_list.cpp`, `overlay.cpp`: `[audio] speakers` (`auto`, `stereo`, `5.1`, and on the Mac `headphones`, shown as
    "Spatial headphones"), on F10's Game page and in both launcher lists: it takes effect while playing. `cfg::Desc::offered` (`settings_file.h`) is how many
    of a choice's leading values a menu or `--describe-settings` offers; on Windows `speakers` offers three (`audio::OfferedSpeakerChoices`), so a settings
    file that says `headphones` there still loads, shows as "Spatial headphones (not available here)" and plays stereo. `ChooseSpeakers` returns `spatial`
    for it (6 channels rendered, then the output makes stereo of them); auto never picks it.
  - `sdk/host/audio_sdl.cpp`: the SDL stream is opened at the device's own channel count and its mixer end is the speaker mode (2 or 6 channels, SDL's
    order, changed while playing when the setting changes); the log names the mode, what chose it and the device's channels. In Spatial headphones the
    mixer still renders 6 channels, each block goes through `spatial_mac`'s unit (made when the mode is entered, dropped when it is left, the plain 5.1 mix
    if it cannot be made) and the stream and `AUDIO_DUMP` get the 2 channels after it. `sdk/host/build.sh` links AudioToolbox, CoreAudio and CoreFoundation
    in every Mac build.
  - `sdk/runtime/xdk/dsound.cpp`: with `DSOUND_STATS` another line every 2 s with the energy of each output channel in dB (L R, or FL FR FC LFE BL BR).
  - `sdk/runtime/audio/wav_dump.h` (new), `sdk/host/audio_sdl.cpp`: `AUDIO_DUMP=<file.wav>` writes what is sent to the device as an N channel 32 bit float WAV
    (the header made right every 0.1 s); a file of its own for each speaker mode of the run and for each relaunched instance.
  - `sdk/harness/null_audio.cpp`: passes the mixer its channel count (2).
  - `sdk/runtime/audio/xaudio2.cpp`, `audio/wave_format.h` (new): the mastering voice is made for the device's own channels (read back with
    `GetVoiceDetails` and `GetChannelMask`), and the source voice has the speaker mode's channels: 2 as before (a 2 channel float `WAVEFORMATEX`) or 6
    (`WAVEFORMATEXTENSIBLE`, `KSAUDIO_SPEAKER_5POINT1` 0x3F, IEEE float), so XAudio2 mixes a 5.1 mix down on a stereo device itself. A change of the setting
    that changes the channels lets the queue play out (30 ms at most), destroys the voice and makes the other. `audio: speakers ...` is logged at start and
    at each change (Report level, so a release build writes it); Spatial headphones plays stereo (`ChooseSpeakersNoSpatial`, one warning each time the setting becomes it); as on the Mac, `kernel::g_relaunching` silences it while the next instance takes over, and `AUDIO_DUMP` works.
  - `sdk/runtime/audio/wav_dump.h`: `DumpPath` (the dump's file names) moved here from `audio_sdl.cpp`, taking the process id instead of calling `getpid`.
  - `sdk/host/spatial_mac.{h,cpp}` (new, Mac only): the 5.1 mix as binaural headphone sound through Apple's AUSpatialMixer, rendered by hand block by
    block (`Create`, `Process`, `Destroy`), then a fixed -1.5 dB trim and the mixer's soft clip on each of the two channels; `sdk/tools/checks/spatial_check.cpp` runs it
    through `sdk/tools/checks/check_surround.sh` (skipped off a Mac).
  - `--prepare` (`app::PrepareOnly`, in `game_code.cpp`, called from `main.cpp` before the settings are read): the same build with no
    window, `progress` lines on stdout, exit 0 or `kExitBuildFailed` with the reason on stderr.
  - `sdk/tools/recomp`: `[xbe] library`, which only a DLL build needs, makes the recompiler write `exports.def` (what the DLL exports: its tables and one
    `__imp__sub_XXXXXXXX` name for each function) and `imports.def` (the same, with `sub_XXXXXXXX` aliases, for the executable's
    import library). `IMAGE_LIBRARY` and `IMAGE_SECTIONS_HASH` are in `image_symbols.h`, so the executable has them without the DLL: the
    hash used to come from the generated `x86_func_mapping.cpp`, which the DLL now holds. Hooks are declared `X86_HOST_API` (no
    separate export header: the declaration exports them under mingw). `sdk/tools/symbols` takes an optional `--library`.
  - The ABI stamp, `X86GameCodeStamp` in the DLL (`xbe-game-code abi=<token> image=<hash> symbols=<hash>`), which `dispatch::Load`
    compares with the text `app/game_code.cpp` builds from `game_code_flags.h` and `image_symbols.h`, failing with `kExitStaleGameCode`.
    `XbeRecomp.cmake` computes the token (a SHA-1 of the flags and of the files that define the executable's ABI and replacements,
    listed in `game_code/abi_inputs.txt`) and `sdk/tools/recomp` writes the rest: `IMAGE_CODE_STAMP` in `image_symbols.h`, and the
    stamp in `x86_func_mapping.cpp` (compiled only for the DLL), which needs `-DXBE_GAME_CODE_ABI=<token>`.
  - `sdk/runtime/app/game_build.cpp`/`.h`, `game_code.cpp`, `game_code_recipe.h`, `achievements.cpp`, `window_icon.cpp`, `app.h`, `main.cpp`:
    the first start also makes a game's pictures from the player's disc (the SDK knows only a tool, a recipe version and two disc files): `MakePictures`
    runs `buffy_config --pictures` over files it takes from the disc into `<data>`, behind a marker of its own (`<data>\pictures.stamp`, the
    recipe's version, `kPicturesRecipe`), so a start with a current DLL makes them too (`EnsurePictures`, in a normal start and in `--prepare`).
    A picture that cannot be made is a line in `logs\compile.log` and never a failure. `Icon()` looks in the data folder after the folder beside the
    exe, and `app::SetWindowIcons` (Windows) sets `<data>\Buffy.ico` on the game window. `shortcut.cpp` (`app::UpdateShortcut`, Windows, from `main.cpp`
    after `PrepareGameCode`) keeps `<title>.lnk` beside the exe, with the data folder's icon and a `--data` when the data folder is not the exe's, written again when its target or
    arguments are not this start's.
  - `sdk/tools/LLVM-LICENSE.txt`: the licence text for the clang and lld the first start runs.
  - `sdk/tools/tool.manifest`: the manifest the Windows command line tools carry (UTF-8 command line and file names, long paths).
  - `sdk/cmake/XbeRecomp.cmake`: `XBE_ICON` (an .ico a game sets before `add_xbe_image`) is the executable's icon resource (ICON 1 beside the manifest); a
    game that sets none has no icon, as before.
  - `sdk/cmake/XbeRecomp.cmake`: `XBE_GAME_CODE_DLL` leaves the generated sources out of the executable, gives it the import library, the
    delay loading and the module definition file, and adds the `game_code_dll` target, which builds the DLL with the first start's
    commands for checking. The flags are in one place, written to `game_code_flags.h` for the executable.
- `tools/package_windows.sh`, `audit_windows_package.py`, `windows_player_readme.txt`, `sdk/THIRD_PARTY.txt`: the Windows release and its audit,
  and the notices of the compiler and runtime it carries. `tools/sim_first_start.sh` and `first_start_check.cpp` play the first start on a Mac.
- `sdk/runtime/gpu/state.h`: render state numbers for XDK 4432.
- `sdk/runtime/kernel/memory.cpp`: macOS shared memory for the physical window, and commits on 16 KB host pages.
- `sdk/runtime/kernel/threads.cpp`: macOS thread names. Binding to a core does nothing, as macOS has no way to do it.
- `sdk/runtime/kernel/boot.cpp`: restarting into the game finds the executable the macOS way, keeps its arguments, says
  it's a restart through `XBE_RELAUNCHED`, and logs a failed restart.
- `sdk/host/`: new. The macOS program: SDL window, events, sound, and the software renderer's picture as the fallback.
- `sdk/runtime/gpu/vk.cpp`, `vk_loader.cpp`, `vk_loader.h`: run on macOS: MoltenVK opened directly, a Metal surface, the
  portability extension and BC textures turned on, the menu drawn with ImGui as on Windows, and screenshots.
- `sdk/runtime/app/overlay.cpp`: builds outside Windows, showing only the settings that the Vulkan renderer and SDL host
  act on. Its controller reading no longer takes the stick clicks that open the menu as closing it again.
- `sdk/host/ui_events.cpp`: new. SDL's events into ImGui, as v1.91.0's SDL3 backend doesn't build against SDL 3.2 or later.
- `sdk/runtime/gpu/vk.cpp`: the picture reaches the window through `kBlitHlsl` when anything changes it (the game's gamma
  ramp, `[graphics] brightness`, sharpening, the colour look, SMAA), averaged down first above 100% render resolution, as `d3d12.cpp` does.
  With nothing to do it keeps the plain blit. It also takes `smooth_2d`, the HUD's sharpening, `console_textures` and texture packs from `d3d12.cpp`.
- `sdk/runtime/gpu/vk.cpp`, `vk_reuse.h`: the Vulkan renderer reuses what the draw before set, as `d3d12.cpp`'s repeat path does: a draw with the same game state,
  in the same command buffer with nothing recorded between, on the same targets and with the same vertex layout, 2D placement and settings, records only its
  vertices and the draw call; a descriptor set holds the views and samplers alone (the draws' two constant buffers are dynamic uniform buffers, named when the
  set is bound), and is shared by the draws of a frame that hold the same; a constant block with the bytes of the draw before's in the same ring is not uploaded
  again (`XBE_VK_NO_CONST_REUSE=1` turns that part off); a pipeline or set already bound is not bound again. `XBE_VK_NO_REUSE=1` turns it all off. `sdk/tools/checks/check_vk_reuse.sh` (from `tools/gates.sh`) checks the
  decisions and that every function of `vk.cpp` that records a command says so.
- `sdk/runtime/gpu/vertex.cpp`, `vertex.h`, `vk.cpp`: `LinesToQuads` draws pretransformed lines as the console pixels they cover, as a target's own lines
  leave gaps once it's upscaled. The menus' unselected text is made of them. `d3d12.cpp` doesn't call it yet.
- `sdk/runtime/gpu/common.cpp`, `common.h`: the colour looks and SMAA's source moved here from `d3d12.cpp` for both renderers.
- `sdk/runtime/gpu/backend.h`, `sdk/runtime/xdk/d3d8.cpp`: `g_swaps` counts frames whichever backend shows them; the
  fallback's log line no longer names Direct3D 12.
- `sdk/runtime/xdk/d3d8.cpp`: `DrawIndexedVerticesUP` no longer adds the base vertex from `SetIndices`, as the XDK's own
  routine doesn't. It read vertices from the wrong memory, drawn as large flickering polygons.
- `sdk/runtime/xdk/d3d8.cpp`: a host `D3DDevice_IsBusy`, as the library's reads GPU registers that don't exist here.
- `sdk/runtime/xdk/d3d8.cpp`: `EndPush` runs the vertex shader constant loads (0x1EA4 and the 0x0B80 values) a title pushes itself between
  `BeginPush` and `EndPush`, as `Walk` does; it used to store them as simple states and lose them. From Chaos Bleeds (its commit b016c02, where it
  made the menu's particle glow show). Buffy never reaches it: its library has no `BeginPush` or `EndPush`, and its constants go through the
  library's `SetVertexShaderConstant` into the push buffer `Walk` runs. `XBE_ENDPUSH_CONSTANTS=0` brings the old behaviour back.
- `sdk/runtime/app/settings.cpp`, `app.h`: outside Windows, widescreen makes a 4:3 window size wide rather than turning
  itself off. `g_frame_43` lets a game show 4:3 for now, and `WideAspect` is the shape it would otherwise have.
- `sdk/runtime/gpu/d3d12.cpp`: `ApplySettings` leaves the render targets alone while the menu holds the game (`app::Held`), as the
  Vulkan renderer does, so a change of render resolution or widescreen from the menu doesn't blank the picture behind it.
- `sdk/runtime/app/`: `[display] high_frame_rate` and `g_high_frame_rate`, which `Pace` in `sdk/host/main.cpp` follows.
- `sdk/runtime/app/app.h`: `MetalLayer` and `g_pixel_height`, for the renderer and the render scale.
- `sdk/runtime/core/input.cpp`, `input.h`: outside Windows the window thread takes SDL's events and tells of controllers
  through `PadEvent`; the guest's threads only read them. Macs may only pump events on the first thread.
- `sdk/runtime/app/keyboard.cpp`, `core/keys.h`: outside Windows the window thread reports keys and the mouse.
- `sdk/runtime/app/settings.cpp`: builds outside Windows, where the first start opens a 960x720 window on Vulkan, and the
  render scale follows the window's height in pixels.
- `sdk/runtime/app/game_files.cpp`: builds outside Windows, where another release of the game needs `--any-release`.
- `sdk/harness/build.sh`: builds on macOS and arm64, leaves out the Vulkan sources, and takes `HOST_OPT`, `HOST_FLAGS` and
  `LINK_FLAGS`.
- `sdk/harness/README.md`: says macOS as well as Linux.
- `sdk/harness/null_backend.cpp`: stand-ins for two names `xdk/d3d8.cpp` calls directly, drawn frames go to
  `harness::g_show` when a host sets it, and with `XBE_HOST_VULKAN` the renderer setting picks Vulkan.
- `sdk/harness/harness.h`: `g_show` and `g_show_start`.
- `sdk/harness/reference_renderer.cpp`, `.h`: `ReadBgra`, a surface's pixels for the window.
- `sdk/runtime/app/achievements.cpp`: built on macOS, with the note showing a picture where the game supplies one, and notes carried
  across the restart into a level. `sdk/runtime/app/app.h`, `overlay.cpp`, `sdk/runtime/gpu/vk.cpp`: `app::g_ui_picture` for those pictures.
- `sdk/licenses/LiberationSans-OFL.txt`: new, the licence of the menu font.
- `sdk/runtime/kernel/threads.cpp`, `kernel.h`, `objects.cpp`, `xboxkrnl.cpp`: for rewinding the guest in its process (`src/game/rewind.cpp`).
  Each `Thread` reports where it is (`kstate`, the guest esp and return address of the call that blocked it, its native
  stack pointer, its start routine, the guest critical sections it holds) at `Wait`, `KeDelayExecutionThread`,
  `NtYieldExecution` and `SuspendPoint`; the delay and yield now check `SuspendPoint` on the way out as well. A guest thread
  can be held still with `QuiesceGuestThreads` (it stops at its next `SuspendPoint`), and the host threads that write guest
  memory run inside a `HostWriter` that `StopHostWriters` waits for. `RunApcs` waits for the hold before it runs each APC's guest
  code, in the state of the call it was blocked in (a wait or delay that took an APC could otherwise run guest code, Bink's wait
  among it, while memory was being copied).
  The clock, vertical blank (`xdk/d3d8.cpp`), DPC, timer, pad poller (`xdk/xapi.cpp`), sound pump and mixer (`xdk/dsound.cpp`) threads use it.
  None of this bookkeeping runs until a game calls `kernel::EnableRewinding()` (before its first thread starts): the host
  writer gate, `EnterBlocked` and `LeaveBlocked`, and the counts of critical sections and locks held, all test `kernel::Rewinding()`
  first, one relaxed load. `SuspendPoint` itself reads two more flags (the hold, a thread to stop); the native frame address
  it takes (`__builtin_frame_address(1)`, which needs frame pointers) is read only when a thread actually parks.
- `sdk/runtime/kernel/memory.cpp`, `memory.h`: `CaptureSnapshot` copies every committed range, the allocated part of the
  physical window (once) and the allocator tables.
- `sdk/runtime/kernel/rewind.h`, `rewind.cpp`, `objects.cpp`, `files.cpp`, `threads.cpp`, `xboxkrnl.cpp`, `memory.cpp`, `cpu/dispatch.cpp`: a restore
  of a snapshot, for a game that rewinds in the process (`src/game/rewind.cpp`). `mem::RestoreSnapshot` makes the commit state and the
  allocator tables the snapshot's and copies the bytes back. `CaptureKernel` and `RestoreKernel` keep the handle table (the objects it names
  stay alive), the pointer table, each object's signal, owner and recursion, the open files' positions and directory listings, the
  timers and DPCs (their deadlines on the steady clock moved by the time between the two), each thread's context and APCs, and the
  guest clock and time stamp counter (set from the snapshot's absolute reading). `PlanRestore` compares the threads with the snapshot's
  and refuses before anything changes; a thread whose start routine the game names (a sound stream's) may be stopped (it leaves at its
  next `SuspendPoint` without writing guest memory) or started again from its entry, as the same `Thread`, with the same stack and handle.
  The timer, DPC and sound pump threads now enter the host writer gate before they take an item, so none is held across a restore.
- `sdk/runtime/xdk/rewind.h`, `xapi.cpp`, `bink.cpp`: `CaptureInput` and `RestoreInput` keep the XInput handle table (a handle is guest memory, the pad
  it names is on the host: one closed after the snapshot would leave the title polling a handle that is gone), and `ForgetMovies` clears
  the Bink frames held back for the 120 fps pacing, which are named by guest address.
- `sdk/runtime/xdk/rewind.h`, `d3d8.cpp`, `dsound.cpp`: `CaptureDevice` and `RestoreDevice` copy the host's Direct3D state (shader tables, `g_state`,
  surfaces, the immediate mode and user pointer vertex state; three function statics moved to file scope for it), `CaptureSound` and
  `RestoreSound` the voices and the callbacks waiting. `gpu::Backend::ResetResources` (no-op by default; the Vulkan backend drops its
  textures and targets after the GPU is idle, the threaded renderer forwards it) makes everything made from guest memory again.

  Host state read through and left alone, as a restore needs nothing of it: `gpu/texture.cpp`'s dirty epochs (they only change what a
  texture cache compares, and `ResetResources` empties the caches), `gpu/vertex.cpp`'s `g_frame_sides` (set again every frame), `kernel/boot.cpp`'s
  launch and display hand-over (the front end and relaunches only), `kernel/disc.cpp` (the mounted image, read only), and `xnet.cpp` (the
  sockets close at a relaunch; a title that opens them in a level would need them kept). `VkBackend::ResetResources` has been read but not run: the
  headless harness has no Vulkan device, and `ResetResources` is not written for the Direct3D 12 backend.
- `sdk/runtime/kernel/rewind.h`, `rewind.cpp`: `PlanRestore` takes `check_main`; false leaves the calling thread's own place out, so a game can ask
  from anywhere whether the other threads allow a restore, and decide before it commits to one. `kernel::g_relaunch_hook` (`boot.cpp`) is called
  first in `Relaunch`, so a game that keeps snapshots frees them before the next instance starts.
- `sdk/runtime/kernel/memory.h`, `memory.cpp`: `mem::SnapshotSize` (what a snapshot would copy now), `ReserveSnapshot` (a buffer of that size with every
  page touched, so the first snapshots do not wait for the system to supply pages) and `ReleaseSnapshot`. A snapshot that finds its buffer too small
  makes a new one, 12.5% larger than it needs (`Snapshot::reused` says which). `mem::DiffSnapshot` counts the bytes that differ between the
  guest's memory and a snapshot, for checking a restore.
- Review fixes to the rewind (`kernel/threads.cpp`, `objects.cpp`, `rewind.cpp`, `xboxkrnl.cpp`, `xdk/*`, `gpu/*`):
  - `xdk::FlushDevice` finishes what the renderer was given while the guest is held, before a restore replaces memory. `gpu::Backend::SupportsReset`
    (false by default; the Vulkan backend, the threaded renderer over it and the harness's null backend say true) and `kernel::CanMeasureStack`
    (false on Windows, where `HostStackBase` cannot ask) let a game keep the rewind off where it cannot be done right.
  - `kernel::HoldPoint` is for a thread that waits by polling guest memory (the CLocker spin): it says it runs before it looks at the hold and waits,
    in its blocked state, while the guest is held. `PlanRestore` refuses when a thread would come out holding a different number of critical
    sections or locks than the snapshot had, or sits inside host work (`Thread::host_work`, set around DirectSound's completed callbacks).
  - `CaptureKernel` takes a callback that runs with the dispatcher and the tables locked; the game copies guest memory there, so the objects and the
    memory agree. Waits and delays look at `Thread::doomed`, so `StopThreads` can stop a thread blocked in one; when it fails, the threads that had
    already left start again from their entry (`g_rewind_fail_stop` makes it fail, for a test). `KernelSnapshot::Clear` lets go of the objects, files and
    thread references a snapshot holds.
  - `EnsureDpcThread` starts the DPC thread (its stack and KPCR are guest memory) before the first snapshot. The device snapshot keeps
    `SwitchTexture`'s lazily made header table. `TakeGateWaitNs` reports the longest a host writer waited at the gate.
- The game code as a Mach-O dylib for the macOS host (`sdk/host/build.sh --game-code-dylib`): `cpu/x86_ops.h` has `__APPLE__` branches (`X86_WEAK_FUNC` defines
  nothing in the dylib, the host's `X86_HOST_API`/`X86_FUNC` are default visibility, `X86_EXTERN_FUNC` goes through a slot `dispatch::Load` fills by name,
  `X86_TRACED_FUNC` is refused); `cpu/dispatch.cpp` has the dlopen loader (`dispatch::Load(path, stamp)`, `Describe`), `cpu/libc_exports.cpp` is Windows only;
  `app/game_build.cpp` builds a dylib when `Recipe::target` is `Target::MachO` (tools without `.exe`, `ld64.lld`, `WriteAliasResponse`, `app/macho_export.h` for the
  stamp) and has `BuildFromSources`; `cmake/XbeAbi.cmake` is the ABI token and flags for both platforms (`cmake/xbe_abi.cmake` runs it as a script);
  `harness/build.sh` takes `NO_GEN=1`. `tools/check_game_code_dylib.sh` checks the result. The Windows token changes once with `x86_ops.h`.
- The Mac first start for that build (`sdk/host/first_start.cpp`, `first_start_window.mm`, `app/posix_runner.h`, `host.h`; `sdk/host/main.cpp`):
  `app::PrepareGameCode` and `PrepareOnly` as on Windows, over the same `game_build.cpp`; `--prepare` (windowless, before SDL), `--clean-work`, `--data` and
  `RECOMPLAUNCHER_DATA` (`app::DataDir`: with one named the layout is Windows's, otherwise the Mac app's folder in an app and the exe's folder outside),
  `--option=value`, `--print-paths`. `app::AppFolder` is where the compiler folder is (beside the exe; in an app `Contents/Resources`). The
  achievement pictures and the icon are read from the data folder first (`ach::` icons, the Dock icon from `Buffy.png`). `sdk/host/game_code_dylib.sh`
  also builds `xbe_recomp`, `buffy_config` and `sdk_names.txt` into `<out>/compiler`. `tools/mac/sim_first_start_mac.sh` plays it with no window.
  `sdk/host/bundle.sh` (the old installer's) does not put `compiler/` into an app, so an app made by it stops at its first start with "The app is incomplete"; `tools/package_mac.sh` makes the Mac release's app (milestone M5).
  The build's programs run in process groups of their own, and are ended with their groups on a stop (SIGTERM and SIGINT cancel the build, with the
  window or under `--prepare`); a build killed with SIGKILL leaves its programs listed in `cache/game-code.children`, which the next build (holding
  `cache/game-code.lock`) ends before it starts. Never point `--data` or `RECOMPLAUNCHER_DATA` at `~/Library/Application Support/Buffy` for an
  existing install: a data folder named gives the Windows layout, and `achievements.txt` is then looked for in the folder itself, not in `logs/`, so the
  earned achievements of the app's own layout would not be found.
- The Mac release (`tools/package_mac.sh`, milestone M5): with `MAC_DEPS` the executable is built with `-ffile-prefix-map` (the repository's path and
  `MAC_DEPS`'s are made relative: no `__FILE__` or debug path names the build machine), the link takes `-Wl,-S` (no debug map: one entry per object
  file, each with this machine's path) and a second search path, `@executable_path/../Frameworks`, so that the one built executable finds its
  libraries beside it (`<out>/Frameworks`) and in an app (`Contents/Frameworks`) (`sdk/host/build.sh`); the tools `game_code_dylib.sh` builds
  get the same prefix map. `tools/mac/check_mac_deps.sh` reads an app's `Contents/Resources/compiler` and `licenses`.
- Recomp Achievements (RecompLauncher's achievements; the library is `third_party/rl-achievements`, see its README): `sdk/host/build.sh` compiles its C sources
  (the harness build takes every file as C++) into `<out>/rl_achievements/librl_achievements.a` when `third_party/rl-achievements` is there, links it into the
  executable (not the game code) and defines `XBE_RL_ACHIEVEMENTS`; the Windows build adds it from the game's `CMakeLists.txt`. Without that definition
  `sdk/runtime/app/achievements.cpp` does nothing with it. The code, all of it inert unless RecompLauncher started the game (`RL_SESSION` in the
  environment): `ach::Connect` (`main.cpp` and `host/main.cpp`, just before `kernel::Boot`: only the game's own process gets there, not the keeper, the
  supervisor, `--prepare` or the first start's build) sends the hello (`GameInfo::recomp_achievements_id`, the version after the last space of
  `GameInfo::version`); `ach::Unlock` sends the first call for an id in a process as an event named by the id, earned before or not; `ach::Frame`
  (`DrawOverlay`, once per presented frame in both renderers) reads the launcher's "quiet", which hides the game's own note (at `Unlock`, at the draw and
  when notes are carried to the next process); `ach::Casual(reason)` and `ach::SaveLoaded()` are for the game. A Casual reason is kept until a
  connection exists (Windows runs `GameInfo::init` before `ach::Start`) and goes to the next process in `XBE_ACHIEVEMENT_CASUAL`, as the notes go in
  `XBE_ACHIEVEMENT_NOTES`, because every level is a new process that connects anew; `XBE_TEST_ACHIEVEMENT` makes it Casual ("debug") first. The
  harness has stand-ins for the new calls.
- `sdk/runtime/gpu/mips.cpp`, `mips.h`: new. `[graphics] generate_mips` (on by default) gives a texture the game ships with one level
  (a plain 2D colour texture of 64 texels or more a side, in a format that decodes as colour: `WantsGeneratedMips` in `texture.cpp`) the rest of
  a chain down to 1 x 1, made on the CPU from the decoded level 0 when it is uploaded, in both renderers (`vk.cpp`, `d3d12.cpp`). A 2 x 2 box mean,
  colour weighted by alpha, and for a texture whose alpha varies, alpha scaled up (never down, at most 4x a level) so as many texels as in level 0
  stay at or over 0x80, so an alpha tested cut-out does not thin out with distance. The guest's description of the texture is untouched, so the
  texture pack's names and the change checks are the same; the host's level count is `Tex::levels`. Draws that are pretransformed, or that the game
  says are 2D (`g_screen_space_test`), read level 0 alone (a second image view in Vulkan, `MipLevels = 1` in Direct3D 12), so HUD, menu and text
  pictures cannot show the extra levels at any render resolution. Switching the setting remakes the texture at its next bind. The log has a
  `mip chains:` line while chains are made or read. `sdk/tools/checks/check_mips.sh` checks the generator.
- **Contact shading (screen space ambient occlusion), Vulkan only.** A game hook (`src/game/scene.cpp`) on `TGameRender::RenderAllSectors`
  (`0x8F4B0`) marks the end of the main 3D view: the outermost return only (portal views recurse into it), in a level only, not for the HUD's
  item view (`CustomViewport_Render`) or a movie. The mark is a new backend call, `Backend::SceneDone(State, SceneProjection)`, carried in
  order through the draw stream (`Op::Scene` in `render_thread.cpp`; `d3d::SceneDone` flushes the title's pushed draws first, as a clear does).
  The default is a no-op (Direct3D 12 ignores it); the null backend logs a per-second `scene:` line. `SceneProjection` is read from the
  game's `mCamera2Screen` (`0x835D68`, a row-major D3DX left-handed matrix: depth `d = m33 + m43 / z`), so it already has the widescreen
  hook's wider field of view. The Vulkan backend then ends the scene's render pass, runs three full-screen passes (`gpu/ao.h`: a ring
  of 12 taps on the depth buffer with normals rebuilt from it, then a depth-aware blur along x and y; the last is blended as a multiply into
  the colour target) and the next draw reopens the pass with its load ops. Its radius is 12 units (about 30 cm; Buffy's model is 65 units);
  it fades out with distance and leaves the sky alone. Transparent passes inside the scene write no depth and are darkened like what is
  behind them. `[graphics] ambient_occlusion` (false) and `ao_strength` (50); `'` switches it off and on; `XBE_AO_DEBUG=1` (or 2) shows the
  term. `sdk/tools/checks/check_ao.sh` compiles the shaders to SPIR-V and validates them.
- **Changing keys from the in-game menu.** The Keyboard and mouse list on the Controls page (`overlay.cpp`) shows each key of an action as a button:
  click it, and the next key or mouse button pressed replaces it; `+` adds a key, `×` takes one away; "Reset keys to defaults" asks first. A key
  another action had moves ("E was Xbox Black, now Xbox X"); the port's own hotkeys (F6, F7, F8, F10, `[`, `]`, `\`, `'`) and keys `keys::kKeys` does
  not have are refused with the reason. F10 or B, or 5 seconds, cancel the wait. While it waits, the press goes to `app::KeyCaptureDown` alone
  (`main.cpp` of the Mac host before ImGui sees the SDL event; `KeyCaptureMessage` at the top of the Windows `WndProc`), so a hotkey does not also
  act and the click or Enter that began the wait cannot bind itself. The rules are `sdk/runtime/core/key_edit.h` (plain functions; `sdk/tools/checks/check_key_edit.sh`
  checks them); `keyboard.cpp` keeps the keys as a snapshot behind a mutex, which `keys::Apply` replaces, so a change counts at once and `FirstKey` follows
  it. `app::DefaultKeys` (`settings.cpp`) is the default of an action with the game's own (`GameInfo::key_defaults`).
- **A game's own placement of 2D, carried in the draw state.** `gpu::State::screen_hud` (a number a game sets, 0 the usual) is set by
  `d3d::SetScreenHud` (`d3d8.cpp`): under the device lock, so the title's own pushed draws come out first with the old value, and it counts as a
  change of draw state (`core::g_state_gen`), so no draw repeats one made on the other side of the mark. It is a plain member of the state, so the
  threaded renderer sends it with the draws (`SendState` compares the state's tail) and each draw sees the value it was made with, however far the
  render or prep thread is behind the game's thread. `gpu::ScreenSpacePlace` is given the draw's `State` first (a placement of a = 1, b = 0, c = 1,
  d = 0 leaves the vertices alone). `gpu::g_screen_space_measure` is called for each draw on the title's thread, as `BackendDraw` gets it, and
  `gpu::ScreenExtent` gives it the draw's x and y extent in pixels (`vertex.cpp`: the front half of `Assemble`, split into `AssembleDraw`, without
  the squeeze or the raw copy), for a game that has to know how big a thing is before it places it. The harness's `CAP` draw lists print `hud=`
  for each draw. Buffy uses them for its HUD (`src/game/widescreen.cpp`).
- **`[graphics] hud_edges`** (on by default; `app.h`, `settings_list.cpp` after `widescreen`, and in both `kLive` lists of `overlay.cpp`, so it is in F10 and
  in the Mac program's `--describe-settings`, and both launcher manifests have it). The SDK only stores it; the game acts on it. Buffy
  (`src/game/widescreen.cpp`, the rules in `src/game/hud_place.h`, checked by `tools/check_hud_place.sh`) hooks the `PostRender` of the HUD's own
  objects (not the pause screen, the dialogue and TIP windows or the letterbox, which are drawn by the same loop), measures each object's draws as the
  game thread makes them, and from the next frame sets `State::screen_hud` to left, right or centred around that object's draws, which
  `g_screen_space_place` and the HUD item's viewport follow.
- **`[graphics] far_shadows`** (off by default; `app.h`, `settings_list.cpp` after `ao_strength`, and in both `kLive` lists of `overlay.cpp`). The SDK only stores
  it; the game acts on it. Buffy (`src/game/shadows.cpp`) hooks `TLoadBalancer::Should_DrawShadows` (`0x1EE3A0`), which the game asks once for each character
  in `ICharacter::Tick` and which says yes for the player's balancer or when the distance in the balancer (`+0x20`, the nearer of the camera and the
  player) is within `350.0`. That constant (`0x663CFC`) is read at 19 places, so the function is hooked and not the constant. With the setting on, the
  answer is yes up to 1000 units. Everything after that is the game's own: the shadow volumes and the fade quad are drawn as for a near character, so
  it works with either renderer. Checked headless in Highschool 1: in windows of 120 frames with 200 to 270 caster frames
  between 350 and 1000 units from the camera, `Should_DrawShadows` said no to all but 1 with the setting off (no volume draws for them) and yes to
  all with it on; each caster the game then found a light for (`TShadowInfo::GetShadowPoint` true: 99 per cent once the level had run a few seconds,
  fewer in its first seconds, while the game queues each one's light) drew its four volume draws and was part of a fade. The light and line of sight
  checks of `GetShadowPoint` do not stop a far caster in a way they do not stop a near one.
- **`[graphics] soft_shadows`** (off by default, Vulkan only; `app.h`, `settings_list.cpp`, both `kLive` lists). A game hook (`src/game/shadows.cpp`) on
  `TIF_EngineAPI_Implement::Context_ShadowFade` (`0x1A410`, `bool enable, float alpha`), which draws the game's shadow fade: once for each group of
  casters of one strength (usually once a frame), a 2D black quad over the whole 640 x 480 frame at an alpha of `ftol(alpha * 255)` (89 for the
  usual 0.35), blended source alpha over, where the stencil buffer is not 0 (the stencil test "0 less than the stencil", and its pass
  operation replaces the stencil with 0, so the quad also clears what it reads); the casters' volume draws before it add to the stencil (z pass,
  increment and decrement with wrap, so a value can be more than 1 or 255). Nothing else in the game uses the stencil. The hook sends a new
  backend call, `Backend::ShadowFade(State, alpha, SceneProjection)`, before the original runs (alpha 1 to 255, the camera of `mCamera2Screen`)
  and again with alpha 0 when it returns (`d3d::ShadowFade`, in order with the draws like `SceneDone`: `Op::Fade` in `render_thread.cpp`), only
  with the setting on. The default is a no-op (Direct3D 12 ignores it); the null backend counts the fades and the draws inside them that are the quad
  (`shadow::IsFadeQuad`, the test the Vulkan backend uses to know the quad by its draw state: four vertices, stencil `LESS` with reference 0 and
  pass operation `REPLACE`, blend source alpha over) and logs a `shadow:` line a second. The Vulkan backend (`VkBackend::SoftShadowFade`, called
  at the top of `Draw`) leaves the quad undrawn and records three full-screen passes (`gpu/shadow.h`): a mask (R8, 1 where the stencil test
  `NOT_EQUAL 0` passes, with the depth buffer attached as a draw does, depth test off, and the stencil operation `REPLACE 0`, so the stencil
  ends as the quad leaves it); the mask blurred along x, weighted by depth (read as a texture, through the projection's `z = m43 / (d - m33)`,
  as contact shading does) so that it does not cross the edge of what the shadow falls on; and the mask blurred along y and multiplied into
  the colour target as `1 - alpha * mask`, which is `dst * (1 - alpha)` inside, as the quad's blend is. The stencil is only tested, not read as a
  texture (sampling the stencil aspect through MoltenVK is not relied on). The blur's reach is `shadow::kEdgeWidth` pixels of a 480 line
  picture each side, scaled with the target's height. Each fade does it in order (a frame has one for each group of casters of one strength: up to three were counted in Highschool 1, and each
  costs the end of the scene's pass and three full-screen passes), and the quad is drawn as the game asks when the viewport is not the whole target
  with a depth range of 0 to 1, no projection came, the passes' shaders or images cannot be made, or the mask pass cannot be recorded (the
  upload ring or a descriptor pool is full: nothing has been changed by then). If a later pass cannot be recorded, that fade's shadow is lost
  for the frame (the stencil is already back to 0). `sdk/tools/checks/check_shadow.sh` compiles the shaders to SPIR-V and validates them.
- **The vertex program's microcode fields, in one place, and an analysis of which part of a lighting program could run for each pixel**
  (`sdk/runtime/gpu/vp_decode.h`, `split.h`, `split.cpp`). The operand and destination fields that `VertexProgramHlsl` read inline (`Tok`, `Src`, the
  write rules of the MAC half, the ILU half and the output) moved into `vp_decode.h` (`VpTok`, `VpDecodeOperand`, `VpDecode`), and `shaders.cpp` calls
  them; what it writes is the same byte for byte. `SplitVertexProgram(words, regs, limits)` (no GPU, no game memory) takes the microcode and
  the draw's `regs` and traces `oD0` back through the data flow of each lane of each half of each instruction (writes in the order the HLSL has them:
  the MAC half's register, the ILU half's, which is R1 when there is a MAC half, then the output; every operand read before any of them). The vertex side is
  every lane in that trace that reads an attribute present in `regs`, a constant indexed by `a0` or oPos (R12), and what those read in turn; the pixel
  side is the rest; the cut is the lanes the pixel side reads that the vertex side defines (and an `oD0` lane the vertex side defines), counted as
  values (a dp3, dph, dp4, rcp, rcc or rsq is one value however many lanes it writes) and as float4. It returns the cut as (register, lane, defining
  instruction and half), the pixel halves with their lanes in program order, for each of them the outputs that also need it (`feeds`), the cut
  registers the pixel side writes again, `seed_conflicts` (two values read through one register lane, or a pixel write to a cut lane before the last read of
  it, which a pixel shader that seeds registers from the cut would get wrong; none in the game's programs), and whether the program qualifies: the
  pixel side reads a constant of the caller's light ranges (`VpSplitLimits::light`; for Buffy c170 to c181 and c105 to c112), nothing only the vertex
  has, `oB0` and `oB1` are not written, and the cut fits `max_cut_float4` (default 4); if not, the reason (`VpSplitFallback`). Nothing calls it yet. The
  rule is the survey's (`split.py`, T119), which re-ran the pixel side from the cut for 1040 real vertices and got `oD0` bit for bit. `sdk/tools/checks/check_split.sh`
  (`split_check.cpp`, `split_cases.h`) checks it over made up programs and random microcode (under the address and undefined behaviour sanitizers); with
  `SPLIT_FIXTURES=<folder of the survey's dumps>` it also compares the split of each of the game's 11 dumped programs with split.py's (`split_expect.py`
  writes split.py's results as text under `build/split`; none of the game goes in the repository), and always that `VertexProgramHlsl` writes the same HLSL
  as `shaders.cpp` at commit f4c2a5b (`git show`) for the made up programs, the game's own and 4000 random microcode programs (`hlsl_dump.cpp`).
- **A settings list that knows the game** (`sdk/runtime/app/app.h`, `settings_list.cpp`, `settings.cpp`, `overlay.cpp`, `core/settings_file.h`,
  `sdk/harness/app_headless.cpp`). The menu, `--describe-settings` and the settings file showed every host setting to every game, so a game that did not
  have the code behind one (Chaos Bleeds and the longer shadow distance) showed a switch that did nothing, and turned it off in a `load` hook that the
  headless harness never ran. `GameInfo::features` now lists what the game supplies (`widescreen`, `screen_hud`, `scene_marks`, `shadow_fade`,
  `far_shadows`, `mouse_aim`, `system_link`), and `GameInfo::checked` lists the host settings that act on any game and that it has checked
  (`graphics.generate_mips`, `graphics.smooth_2d`). A new `cfg::Desc::feature` names the feature a host setting needs and `cfg::Desc::needs_check`
  marks one that needs a check; `settings_list.cpp` sets them (`Needs`, `Checked`). `SettingsList()` leaves out a setting whose feature the game does not list, so
  the menu, `--describe-settings` and the settings file lose it together. A setting that needs a check is shown, and starts off unless the game lists it. The
  values are made at the source: `ApplyGameSettings(Settings&)` turns every such bool off in each `Get()` (the window host's in `settings.cpp`, the harness's in
  `app_headless.cpp`) before the file is read. A hidden setting is not in the list, so no file value reaches it and an old `hud_edges = true` stays unread;
  a checked-type setting is in the list, so the player's own value in the file still wins. `HostSettings(Settings&)` is the unfiltered list that both use.
  Three settings follow from what `GameInfo` already has: `keyboard.mouse_menus` is there only with `in_menus` (a derived feature, not one a game can list),
  `achievements.notify` with `achievements` or `recomp_achievements_id`, and `discord.*` with `discord_app_id` as before; `[controls]` still follows `remap_controls`.
  `kLive`, `IsLive` and `PageOf` (which settings the in-game menu shows and on which page) moved from `overlay.cpp` into `settings_list.cpp` as `kLiveMac`,
  `kLiveWindows`, `IsLive`, `IsLiveOn(windows, d)` and `PageOf`, so that a check can read both platforms' lists; the menu's drawing is unchanged and the
  platform filter stays under the new one. For Hellmouth the list loses `network.join_ip` (the game does not use XNet) and `keyboard.mouse_menus` (it has no
  `in_menus`); the Mac menu and the Mac `--describe-settings` are the same, and the Windows menu loses Mouse in the menus. `sdk/tools/checks/check_settings_filter.sh`
  (`settings_filter_check.cpp`, in `gates.sh`) builds the check for a game with nothing, a game with everything, one with only a Recomp Achievements id, one
  whose `presets` and `live_settings` name settings the filter removes (they must be found), and Hellmouth's own `game_info.cpp`.
- **The in-game menu's model** (`sdk/runtime/app/menu_model.h`, `menu_model.cpp`, `audio/menu_cue.h`; `sdk/tools/checks/check_menu_model.sh`, `menu_model_check.cpp`, in `gates.sh`).
  The menu's state and rules with no ImGui, window, clock or setting of their own, so a painter can draw them and a check can drive them: `app::menu::Menu`
  builds the pages (Picture, Controls, Game, Achievements) from `SettingsList()` with `IsLiveOn` and `PageOf`, with the Keyboard keys door under Keyboard player when
  the keyboard is on and a page only when it has rows; it keeps the focus and the window of nine rows, steps a setting with the arrows by its type (a switch toggles; a
  slider steps by its range, 1 to 50 wide, 5 to 100, 10 to 200, 25 beyond, because `cfg::Desc` has no step; a choice by flag, word, number or text, stopping at
  `cfg::Offered`, a value the build does not offer shown as it is with a note), goes round the pages that exist, and runs the key screen (a row for each action with its
  keys and a slot for one more, waiting for a key for 5 seconds, `keys::Bind`, `Remove` and `Reset` of `core/key_edit.h` with their lines, the refused hotkeys, a click
  0.4 s after a bind ignored), the quit and reset questions, the hints (pad glyphs after the last pad press, key names after a key or the pointer, Q378), the panel's
  text, and the open and close transition (`Transition(now)`, 150 ms, turning round at once). Time comes in with every event; the outside comes in through `Env`
  (the settings list, keys now and apply, default keys, the achievements, the change hook, whether menu sounds are on), so `harness/build.sh` builds it with `settings_list.cpp`
  (it needs nothing the harness lacks). Each event returns a `Result` with the sound cue (`audio::MenuCue`) to play and what happened (`closed`, `save`,
  `quit_game`); `HoldRepeat` turns a held direction into repeated presses as ImGui's navigation did. `overlay.cpp` is drawn from it (the next entry).
- **The in-game menu's sounds** (`sdk/runtime/audio/menu_sound.h`, `menu_sound.cpp`; `app.h`, `settings_list.cpp`; `host/audio_sdl.cpp`, `audio/xaudio2.cpp`;
  `sdk/tools/checks/menu_sound_check.cpp`, run by `sdk/tools/checks/check_menu_model.sh`). The twelve cues of `audio::MenuCue` are made once as the sound thread starts, from the approved mock's
  recipes (a sine or triangle oscillator with an exponential frequency and gain, the gain 0.0001 up to its value in 8 ms and down again; band-passed white noise,
  Q 3, with the centre frequency sweeping exponentially), using the Web Audio formulas, so no sound file ships; the noise comes from a fixed seed and the buffers are
  the same every time. Adjust's pitch is 420 + value * 700 Hz from a table of 64. `Play(cue, value)` is lock free from any thread (a ring of 64 codes; a
  flood loses the oldest); `Mix(out, frames, channels)` is called by both sound outputs for every piece they send, after the game's mix or its silence and
  not tied to `app::Held()`, so the close sound plays as the game resumes: it adds the cue to the front left and right (stereo, the front pair of 5.1, and the stereo that
  spatial headphones end as, after the spatial mixer) and leaves the rest of the piece alone, and with no cue playing does not touch it. XAudio2's `peak`
  (the game's mix, for the report lines) and every `audio:` log line are as they were. `[audio] menu_sounds` (a switch, on by default, "Menu sounds", on the
  Game page, in both `kLive` lists) is what the menu model's `Env::sounds_on` reads, asked after a change, so turning it off is silent and turning it on is heard.
  The painter (`overlay.cpp`) calls `Play` with each event's cue.
- **The in-game menu's look** (`sdk/runtime/app/menu_paint.h`, `menu_paint.cpp`, `menu_fonts.h`, `menu_fonts.cpp`, `menu_font_*.h`, `overlay.cpp`, `licenses/Exo2-OFL.txt`,
  `ShareTechMono-OFL.txt`; `sdk/tools/checks/check_menu_paint.sh`, `menu_paint_check.cpp`, in `gates.sh`). `overlay.cpp` no longer builds an ImGui window: `Menu` (above) is the state, the
  `Painter` draws it into the background draw list in the approved mock's 1280 x 720 design, scaled uniformly to fit and centred, over a backdrop (a radial gradient
  as a 48 x 27 vertex coloured mesh, 4 px scanlines, two rings) that fills the whole window, and `overlay.cpp` is the glue: it turns keys (ImGui's key state, polled: arrows,
  Enter, Space, Backspace, X, Delete, Y, Q, E, Page Up and Down; Esc and F10 stay with the window's own code, the key waited for with `KeyCaptureDown`), the pointer
  (a press on a row, a tab, a key or its +, the little × a key shows under the pointer or when focused, a MORE mark, a question's button, the sounds button; a slider dragged both ways, also past its ends; the wheel, a row a notch, with the focus kept in sight: `Menu::Scroll`, `Menu::RemoveSlot`) and the controllers (edges, the stick's 0.3
  deadzone, `HoldRepeat`) into the model's events, plays each `Result`'s cue with `audio::menu_sound::Play`, saves when it says `save`, posts the quit, and masks what is held
  as it opens and closes as before. The model is not thread safe: every call is made with `UiLock` held (the window thread's F10, Esc and key capture, the pad thread's
  stick click combination, the title thread's `Hold` and the renderer's frame), and `g_open` stays an atomic mirror for the threads that only ask. The menu is drawn while
  it is open and while it fades out (150 ms), when the game has already gone on. Per corner radii are polygons, a CSS box shadow is rings of falling alpha drawn outside
  or inside a shape, a text shadow is offset copies, and the characters neither font has (the triangles, the check mark, the arrows) are drawn as shapes; all of it is
  ImGui draw list calls, so Vulkan and Direct3D 12 draw it alike. The fonts are Exo 2 at 400, 600 and 700 (static instances of the variable font, cut to the characters the menu
  draws, so that ImGui's rasterizer can take them) and Share Tech Mono (as it is, as its licence names a Reserved Font Name), compressed arrays in `app/menu_font_*.h`, baked
  at 36 and 28 pixels; Liberation Sans stays the default font for the achievement notes, subtitles and the frame counter. `cfg::Desc` has a trailing `unit` ("%", " ms")
  the menu appends to a slider's value; `--describe-settings` is unchanged. `ach::Def` has `points` (the menu's Achievements page and `tools/check_recomp_achievements.py`
  read them), `ach::Entries()` and `ach::MenuIcon()` replace `ach::DrawList()`, and `GameInfo::menu_picture` (a PNG in the data folder and the part of it to show: Hellmouth's is all of the 256 square `Buffy.png` the first start makes) is the picture
  beside the title; the renderers give pictures through `app::g_ui_picture` (Vulkan as before, Direct3D 12 now: `D3D12Backend::UiPicture`, a slot in `ui_heap_` after the
  font's for each file, kept until the renderer goes, a file that cannot be read remembered as none). `sdk/tools/checks/check_menu_paint.sh` paints every screen into draw lists and
  rasterizes them in software (no window, no graphics card), checks the glyphs, the corners, where the design's parts are and what a press says, and with a folder as its
  argument writes the screens as PNG files.
  - `XBE_MENU_OPEN=<screen>[:pad]`: a debug aid, inert when unset. A second or so into the run the menu opens by itself on that screen (`:pad` shows the controller's hints):
    `picture`, `picture-scrolled`, `controls`, `game`, `achievements`, `keys`, `keys-end`, `capture` (waiting for a key), `refused` (a key the menu refuses, F6), `quit`, `reset`. A
    screen that binds a key is not offered: it would change the player's keys.
  - `XBE_TOUCH_FORCE=1`: the on-screen touch controls (`app/touch_host.cpp`) show in a Mac window and the left mouse button is one finger, to try them without a phone; no mouse button reaches the game. Inert when unset.
- A game's own dashboard icon as its menu picture and window icon: `GameInfo::picture_from_xbe_icon` (off by default; Hellmouth leaves it off, its picture comes
  from the first start). When it is on and the file `menu_picture.file` names is not in the data folder, `app::EnsureMenuPicture` (`sdk/runtime/app/menu_picture.h`)
  writes it there from the XBE's `$$XTIMAGE` section, an XPR0 resource, before the window is made and before the menu looks for the file, which it does once: in the window
  host after `ChooseDisc`, in the Windows host after `PrepareGameCode`, and in the headless harness before `kernel::Boot`. `sdk/runtime/xbe/dashboard_icon.cpp` reads the
  section (magic, the pixels at the header size in +8, the format dword at +0x18 as `gpu/texture.cpp` reads it: 2D, D3DFORMAT, log2 of width and of height) and decodes DXT1,
  DXT3 and DXT5 with `gpu::pack::ToRgba`, then writes the PNG with `gpu::pack::WritePng` (whole or not at all). Any other format, a missing section, a wrong magic or a
  header size or pixel count that does not fit the section is refused with one `menu picture: none (reason)` log line and the game goes on with no picture, as does a
  folder that cannot be written. The macOS window's icon (`SetAppIcon` in `sdk/host/main.cpp`) is now the file `menu_picture` names, cut to the part the menu shows, instead
  of `Buffy.png` named in the code (the same pixels for Hellmouth, whose picture is `Buffy.png` whole); `--print-paths` names the same file on its `icon` line (and prints
  that line in a static build only for a game that sets the flag). The Windows window and shortcut icons still come from `Buffy.ico` (`window_icon.cpp`, `shortcut.cpp`).
  `sdk/tools/checks/check_xbe_icon.sh` (in `tools/gates.sh`) decodes XPR0 resources and XBEs it makes itself and checks the pixels, the PNG and every refusal; no game data.

- **The Dock icon has Apple's shape (2026-12-10).** macOS shows a window icon as it is given, so the full-square picture sat in the Dock as a
  hard square. `SetAppIcon` (sdk/host/main.cpp) now scales the menu picture's part into a rounded square on Apple's grid (824 in 1024,
  corners of 185, as tools/make_icon.py) with transparent space around it, 512 px, a pixel of soft edge (`AppleIconShape`).
  2026-12-12: on macOS 26 and later the Dock fits the picture into the grid itself, so the icon came out at about 0.8 of the other
  icons' size; there the shape now fills the canvas (corners in proportion, 185 of 824), and earlier macOS keeps the grid
  (`host::DockFitsIcon`, window_mac.mm).

- **120 frames a second is a declared feature (Q382, 2026-12-10).** `display.high_frame_rate` is behind the feature `high_frame_rate`
  (settings_list.cpp `Needs`, and `KnownFeatures`): a game that doesn't list it doesn't show the setting, has it forced off, and its F6
  (sdk/host/main.cpp) and the `BUFFY_HIGH_FRAME_RATE` carry-over (host and harness) do nothing. A game not made ready for 120 only ran twice as
  fast (Chaos Bleeds' window test). Hellmouth lists it. sdk/tools/checks/settings_filter_check.cpp has it in its table.

- **Anti-aliasing on Vulkan (issue #14, 2026-12-12).** The `anti_aliasing` setting (MSAA 2x/4x/8x) did nothing on Vulkan. Frame-size
  targets now get a multisampled twin as in d3d12.cpp; the plain image is resolved from it when read (colour vkCmdResolveImage, depth and
  stencil by sample zero through VK_KHR_depth_stencil_resolve), pipelines carry the count, and the count is the setting lowered to what the
  card takes (gpu/msaa.h, sdk/tools/checks/check_msaa.sh). The setting is now shown on the Mac.
- **Wide taps on Vulkan (issue #14, 2026-12-12).** Vulkan sets kTexWide as Direct3D 12 does, so a pass shrinking an upscaled target averages
  each tap over console texels (check: pixel flags). The final picture is averaged down whenever it is drawn larger than shown.
- **Master volume (issues #13 and #14, 2026-12-12).** `[audio] volume` (a whole percentage, 0 to 200, 100 by default; "Volume" on the Game page, live
  on both platforms) is applied once, by `audio::VolumeStage` (`sdk/runtime/audio/volume.h`, no platform code), to each finished 10 ms block: in
  `xaudio2.cpp` and `host/audio_sdl.cpp` after the game's mix, the speaker layout (and on a Mac the spatial mixer) and the menu's sounds, just before the
  dump, the same gain on every channel. 100 leaves the block untouched, bit for bit; below it the gain is plain; above it `SoftLimit` keeps a sample up
  to 0.8 as it is and bends the rest with 0.8 + 0.2 tanh((x - 0.8) / 0.2), the curve of the mixer's own soft clip, so the output never passes full scale.
  A change moves the gain in a straight line over one block (no click) and logs `audio: volume N%` (also at the start, when it is not 100).
  `tools/describe-settings.json` and both `recomplauncher*.json.in` have the setting; `sdk/tools/checks/surround_check.cpp` (check: surround) and
  `settings_filter_check.cpp` check it.
- **Sound sliders (issue #15, 2026-12-13).** Six `[audio]` settings (`enemies_volume`, `grunts_volume`, `footsteps_volume`, `water_volume`,
  `animals_volume`, `ambience_volume`; 0 to 100, step 10, 100 by default; listed right after Volume in the menu's Game page and the settings file, live,
  and not in `--describe-settings`, so in no launcher: `GameInfo::options` entries with `cfg::Desc::after = "audio.volume"`, `step = 10` and `menu_only`,
  `src/game/sound_groups.cpp`). The gain sits in the SDK's mixer, not in the game's volume maths, which has no one place for it (a 3D sound's level goes
  through ComputeDBVolume 0x66BB0, which remaps it and multiplies the game's sliders again, and SetVolume 0x69780 and the scripts' fades rewrite it
  later): `xdk::SetVoiceGroup(buffer, group)` and `xdk::SetSoundGroupGain(group, gain)` (`sdk/runtime/xdk/sound_groups.h`), a per voice group number
  and a table of group gains (`audio::SoundGroups`, `sdk/runtime/audio/sound_groups.h`, no platform code) that `dsound.cpp`'s Render multiplies each
  voice's samples by, before the output and the reverb send. A gain moves in a straight line over the 10 ms block that sees it, and a group that is 1
  at both ends of a block is not multiplied at all, so with every slider at 100 the mix is bit for bit what it was (check: surround). Rewind copies
  the voice with its group; the gains are the player's settings and stay. The game's hook is after CSoundBufferDS::CreateSoundBuffer (0x667D0): it reads
  the sample's name (CSample + 0x10) and sorts it by `src/game/sound_group_rules.h`, every time and group 0 too (the guest's buffers are pooled). The
  rules (the sound's folder, else a word or prefix in its file name, else a short list of the loose files in chars\common; dialogue from 850 up in
  gen_dialogue.rpe is Buffy's grunts for `bfy` and the others' efforts for every other speaker, who are in Enemies) were worked out from the disc's 3228
  sound names and 10 levels' plays; `tools/check_sound_groups.sh` checks them on made up names and, given the survey's list, on all 3228. Weapons and
  hits, the interface, story dialogue and music are in no group. `DSOUND_STATS=1` logs each group's energy before and after its gain every 2 s.
  The SDK got three things for it that any game can use: `cfg::Desc::step` (a slider's own step, drags snap to it), `after` (listed after another
  setting) and `menu_only`.
- **Achievement notes: who shows them, a test note, progress (2026-12-13).** Three changes to the SDK's achievements and menu.
  (1) `app/achievement_notes.h`: one rule says who shows an earned achievement's note (Wayfarer's lock first, then RecompLauncher asking the game to
  hide its own, which no longer applies when the Mac window is full screen: RecompLauncher's Big Picture mode makes the game a full screen Space
  that its pop-up is never drawn over, and the player saw nothing). It is used when an achievement is earned, when notes are drawn and when
  they are carried to the next process of a level restart; the earned line in the log gives the reason (`Wayfarer shows it (lock held)`,
  `RecompLauncher asked to show it`, `shown here: full screen, RecompLauncher's note can't show over it`, or the note being off). A note may show
  twice if RecompLauncher ever does draw over a full screen game. (2) `menu::Env::actions` (`ActionRow`, `RowKind::Action`): a button row on the
  menu that runs a callback and is listed under a named setting; it is in no settings file, `--describe-settings` or launcher
  (`tools/describe-settings.json` is unchanged). The overlay has one, "Show a test note" under Achievement notes, which calls `ach::TestNote()`:
  the note is drawn through the normal path (the first achievement's picture, "Test note"), shown whoever else shows notes and with the setting off
  too (then the menu says real notes will not show), unlocks nothing and writes nothing. (3) `ach::Def::counter` and `target`: the Achievements
  page shows "82 / 100" on a row that has them until it is earned (capped at the target; `ach::Entry::count`, `menu::AchRow`, `Row::progress`).
  `src/common/game_info.cpp` sets them for `kills_100`, `kills_250`, `kills_500` (counter `kills`), `kills_pole_20` and `kills_crossbow_5`, through
  `Counted(...)` round the entry so that `tools/check_recomp_achievements.py` reads the entry as before.
