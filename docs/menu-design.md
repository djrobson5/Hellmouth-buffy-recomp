# Design: a game-aware in-game menu and settings list (T122)

The SDK's settings list (`sdk/runtime/app/settings_list.cpp`) and the in-game menu (`overlay.cpp`, F10) show every host setting to
every game. A game can add its own (`GameInfo::options`, `live_settings`) but can't take any away. So Chaos Bleeds shows four
switches that do nothing there (HUD at the screen edges, contact shading, soft shadows, the longer shadow distance). To stop two
others acting by default, it turns them off in a `GameInfo::load` hook, which the headless harness never runs.

The goal: each game's menu, `--describe-settings` (Wayfarer, RecompLauncher) and settings file show only what applies to that game,
without per-game flipping. Built here first (Hellmouth's SDK is the one the others merge from), then carried to Chaos Bleeds, before
the SDK gets its own repo (T123).

Shape, as proposed 2026-12-10 and agreed in outline:

1. A host setting is either general (always shown) or needs the game's help. Those that need it are shown only when the game says it
   supports them. Opt-in, so a new game starts clean.
2. A setting the game doesn't support is also off, whatever an old settings file says.
3. Per-game defaults for general settings are data in `GameInfo`, not a `load` hook.
4. The filter sits where the list is built, so the menu, `--describe-settings` and the settings file agree.

Proof wanted: Hellmouth's `--describe-settings` output and menu list unchanged byte for byte; Chaos Bleeds' four dead switches gone.

## Questions

- **Q370** A general setting that would act on a game but hasn't been checked on it (generate_mips on Chaos Bleeds): hidden, or
  shown and off by default? **Shown, off by default until checked** (user, 2026-12-10). Hiding a working option would make it
  silently disappear; "off until checked" costs nothing.
- **Q371** How a game says what it supports: by feature name or by setting name? **By feature name** (user, 2026-12-10). The game
  lists features (`screen_hud`, `shadow_hooks`, `scene_marks`, ...); the SDK knows which settings each brings. A feature matches the
  code the game wrote (a call to `ShadowFade`), and a setting the SDK later adds to a feature reaches every game that has it.
- **Q372** How a game says which general settings it has checked (Q370): a "checked" list, or explicit defaults? **A "checked" list**
  (user, 2026-12-10). Listed ones keep the SDK's default; the rest are shown and start off. A new enhancement starts off everywhere
  until someone checks it on that game. Explicit per-game defaults stay possible as an extra (Chaos Bleeds' widescreen on), not the
  main way.

## Draft: which setting goes where (for Q373)

From the code that reads each setting (2026-12-10). SDK defaults are those in `app.h` `Settings`.

**Needs a game feature (hidden unless the game lists it, and then off):**

| Feature | Settings | What the game supplies |
|---|---|---|
| `widescreen` | graphics.widescreen | its own wide picture (Hellmouth `src/game/widescreen.cpp`; Chaos Bleeds the game's anamorphic mode) |
| `screen_hud` | graphics.hud_edges | HUD pieces marked with `d3d::SetScreenHud` |
| `scene_marks` | graphics.ambient_occlusion, ao_strength | the end of the 3D scene marked (contact shading) |
| `shadow_fade` | graphics.soft_shadows | `d3d::ShadowFade` |
| `far_shadows` | graphics.far_shadows | its own shadow-distance hook (Hellmouth `src/game/shadows.cpp`) |
| `mouse_aim` | keyboard.mouse_aim, mouse_sensitivity, mouse_invert_y | a held button that aims with the left stick (Buffy's left trigger, hard-coded in `keyboard.cpp` today) |
| `system_link` | network.join_ip | XNet co-op (neither Buffy game imports XNet) |

**Derived from what `GameInfo` already has (no new declaration):** keyboard.mouse_menus (needs `in_menus`), achievements.notify
(achievements or a Recomp Achievements id), discord.* (`discord_app_id`), [controls] (`remap_controls`, as today).

**Shown, on only where the game has checked it (Q372; only the ones whose SDK default is on matter):** graphics.generate_mips,
graphics.smooth_2d. display.high_frame_rate is off by default anyway, so it's shown off until set.

**General, always shown:** display.* (mode, screen, refresh, width, height, vsync, show_fps, render_percent); graphics.anti_aliasing,
smaa, upscaler, upscaler_quality, anisotropic_filtering, lod_bias, console_textures, sharpening, colour_look, look_strength,
brightness, hdr, renderer; movie_display, movie_subtitles, movie_sharpening, cutscene_audio_delay; textures.*; input.*;
audio.speakers; window.*; keyboard.enabled, player. The platform filter (`kLive`: what each renderer acts on) stays as it is, on top.

Effect on Hellmouth: everything the same except network.join_ip and keyboard.mouse_menus, which go (both do nothing there: Hellmouth
sets no `in_menus`, so `keyboard.cpp` never reads mouse_menus; corrected 2026-12-10 after the build agent found it). recomplauncher.json
lists neither. Effect on Chaos Bleeds: widescreen stays; hud_edges, contact shading, soft shadows, longer shadows, mouse aim and join_ip go;
generate_mips and smooth_2d start off until checked.
- **Q373** The draft above: **agreed as it stands** (user, 2026-12-10). Shadows are two features (`shadow_fade`, `far_shadows`);
  mouse aim is a feature; join_ip goes from Hellmouth too. Chaos Bleeds lists smooth_2d as checked (every window test ran with it on);
  generate_mips starts off there.

## As built (T122, Hellmouth, 2026-12-10)

- `GameInfo::features` (names) and `GameInfo::checked` ("section.key"), after `presets`. `cfg::Desc` gets `feature` and `needs_check`,
  set in `settings_list.cpp` by `Needs(...)` and `Checked(...)`. The SDK's known features: `KnownFeatures()`, seven names. `in_menus` is an
  internal derived feature (`GameInfo::in_menus` set), for `keyboard.mouse_menus`; a game can't list it.
- `HostSettings(Settings&)` is the unfiltered host list. `SettingsList()` drops hidden ones and adds the game's options.
  `ApplyGameSettings(Settings&)` forces hidden and unchecked bools off; both `Get()`s call it (window host `settings.cpp`, harness
  `app_headless.cpp`) before the file is read. Hidden non-bools are only left out of the list.
- `achievements.notify` also shows with `recomp_achievements_id`. `discord.*` and `[controls]` keep their existing conditions.
- `kLive`, `IsLive` and `PageOf` moved to `settings_list.cpp` (`kLiveMac`, `kLiveWindows`, `IsLiveOn`) so a check can read both
  platforms; overlay.cpp's drawing is unchanged.
- `sdk/tools/checks/check_settings_filter.sh` (in gates.sh, Both): bare, full, Recomp-only, bad lists, and Hellmouth's real `game_info.cpp`. Names in
  `features`, `checked`, `presets` and `live_settings` must exist. `--menu` prints the per-page menu lists.
- Result for Hellmouth: the full list loses `network.join_ip` and `keyboard.mouse_menus`; the Mac menu and the Mac
  `--describe-settings` are unchanged; the Windows menu loses "Mouse in the menus". Full gates passed (out/gates-menu).

## The menu's look (2026-12-10)

Mock: https://claude.ai/artifact/FtrNsGAYFq4GYNT6JE3g7b (user: "looks and sounds great right out of the box"). An original look in
the spirit of the early-2000s console dashboards: near-black green ground, lime glow, asymmetric rounded panels, pill page tabs,
a monospace for values; sounds synthesized (move blip, on/off chimes, pitched slider tick, page whoosh, select chord, end-of-list
thud, open/close swell), with a menu-sounds switch. No console maker's logos, fonts or recorded sounds.
- Corner: the game's own picture from its disc (the dashboard image the first start already extracts for the icon) beside
  SETTINGS. Box art can't ship in public releases (user, 2026-12-10). No SDK or project name in the menu.
- The SDK's own repo will be called **Greenlight** (user, 2026-12-10; T123).

## Building the look (T124)

Facts: while the menu is open, both sound feeders (`sdk/host/audio_sdl.cpp`, `sdk/runtime/audio/xaudio2.cpp`) write silence
(`app::Held`), so the menu's sounds are mixed in there. Pictures reach the menu through `g_ui_picture`, which only the Vulkan renderer
has. The sounds are the mock's recipes, synthesized in C++ at start; no sound files ship.

- **Q374** Menu-sound controls? **A "Menu sounds" on/off switch on the Game page, on by default, at a fixed quiet level** (user,
  2026-12-10). No volume slider.
- **Q375** The keyboard key page: mock it first, or build it in the page style? **Mock it first** (user, 2026-12-10). Added to the
  mock as Controls > Keyboard keys: a row per action with its keys as capsules and a dashed +, a yellow "PRESS A KEY… 5" wait
  (any key or mouse button binds; F10 cancels; 5 s timeout), X removes, refused hotkeys and moved keys explained in a note box in
  the side panel, "Reset keys to defaults" as the last row with a confirm dialog. "Menu sounds" added to the Game page (Q374).
- **Q376** Behind the menu: the paused game darkened and tinted, or the mock's solid backdrop? **The solid backdrop, as in the mock**
  (user, 2026-12-10): the menu covers the game completely.
- **Q377** Opening and closing: instant, or a short transition? **A quick ~150 ms transition** (user, 2026-12-10): the backdrop fades in
  while the panels slide up a little and brighten; the reverse on close. F10 during the transition acts at once.
- **Q378** Button hints for keyboard players: **follow the last input** (user, 2026-12-10): pad glyphs after a pad press, key names
  after a key press or mouse move (Enter Select · Esc Back · Q / E Pages · X Remove). The mouse keeps today's use: click rows,
  drag sliders both ways, click tabs.
- **Q379** Pictures on Direct3D 12: **add picture drawing to the D3D12 renderer** (user, 2026-12-10), so the disc picture and the
  achievement icons show on both renderers. Untestable on the Mac: rides the next release's laptop test.

### Build plan (T124)

The spec is the mock's source, kept at ~/Projects/Buffy-steps/menu-look/spec/mock.dc.html (sizes, colours, fonts, sound recipes).
The design is 1280×720; other windows scale it uniformly to fit and the backdrop fills the rest (4:3, 21:9, small windows).
It is a re-skin: every behaviour of today's overlay.cpp stays (key capture and its timeout, binding rules in key_edit.h, pad
masking, save on close, setting_changed, the key list only with the keyboard on, achievements list, the Windows message path).

1. **Menu model**: pages, focus, scrolling, value steps, the key screen's states, which hints show (last input), the open/close
   transition clock, all with no ImGui in it; a gate check in the style of check_key_edit.sh.
2. **Sounds**: the mock's recipes synthesized once at start (seeded noise), mixed after the silence fill in both feeders
   (stereo, 5.1 and spatial paths), not tied to the held state (the close sound plays as the game resumes), no `audio:` lines;
   `menu_sounds` on the Game page, on by default, in both live lists; a check of the buffers.
3. **Drawing**: Exo 2 + Share Tech Mono (OFL, static weights, licences added to both package audits), the look, the 150 ms
   transition, a GameInfo field for the disc picture (cropped with UVs: Buffy.png is also the app icon), a debug switch that
   opens the menu at start on a named page so a window test can screenshot each screen, glyphs checked against the fonts.
4. **D3D12 pictures**: g_ui_picture for the D3D12 renderer.

Then a reviewer agent, the gates, and a Mac window test with the user's go-ahead.

### As built (T124, 2026-12-10)

Steps 1–4 built by agents, reviewed (two fixes: the disc picture is the data folder's full-square 256 px Buffy.png, UV 0..1;
mouse wheel + clickable MORE + a × on a hovered key capsule), gates passed (menu model 389, menu paint 123). Patches:
~/Projects/Buffy-steps/menu-look/step1–4. Mac window test 2026-12-10: user "feels good" (buffy_092.log: menu open, speakers
5.1 → auto, settings saved, closed). Owed: the Windows laptop test (T125: D3D12 pictures, both renderers, sounds, key hints).

### 120 frames a second is a feature (Q382, 2026-12-10)

In Chaos Bleeds' window test the "120 frames a second" setting doubled the game's speed: its game code was never made ready (the
camera120 work is parked). The user: 120 fps is something a game has to declare. Feature `high_frame_rate` gates
display.high_frame_rate (hidden and forced off when undeclared), F6, and the BUFFY_HIGH_FRAME_RATE carry-over; Hellmouth declares it.
