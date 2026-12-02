# Recomp Achievements (rl-achievements)

The small C library a recomp uses to report achievements to RecompLauncher. Hellmouth links it into the program (not into the game code
the first start builds), and it does nothing unless RecompLauncher started the game (`RL_SESSION` is in the environment).

- Upstream: https://github.com/elripalda/RecompAchievements
- Commit: `ba51afdb16f59bd6bb3a7171a39c9b7ef2ae96f6` ("Android builds: session from the opening intent, channel over a local port (#3)")
- Licence: the Recomp Achievements License 1.0 in `LICENSE`. It lets a Game use, change and ship the library for free as long as that file and
  its copyright notice stay with the source, and the notices of the third-party parts stay with them. Hellmouth itself stays MIT; this folder
  carries its own licence. The three licences (this one, rcheevos, cJSON) go in both release packages (`licenses/`).

What is here, copied byte for byte from the commit above:

- `LICENSE`
- `sdk/include/rl_achievements.h`, `sdk/src/rl_achievements.c`
- `sdk/CMakeLists.txt` (the Windows build adds this folder as a subdirectory; the Mac build, `sdk/host/build.sh`, compiles the same sources itself)
- `sdk/third_party/cjson` (cJSON, MIT, with its `LICENSE`)
- `sdk/third_party/rcheevos` (rcheevos, MIT, with its `LICENSE` and `VERSION`)

Left out: the upstream `README.md`, `docs/`, `examples/`, `sdk/bridges/` and `sdk/tests/`. The tests are run from a clone of the upstream repository
(`cmake -S sdk -B build -DRL_ACH_TESTS=ON`, `./build/test_rules`, `python3 -I sdk/tests/fake_launcher.py ./build/test_channel`).

Changes made to get it to build: none.

Where Hellmouth uses it: `sdk/runtime/app/achievements.cpp` (the connection, the events, `Casual`, `SaveLoaded`, `Frame`), with the id and the
list in `src/common/game_info.cpp` and `tools/recomp-achievements.json`.
