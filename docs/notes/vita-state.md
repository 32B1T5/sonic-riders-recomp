# State of the PS Vita port (2026-12-29)

Read this at the start of every Vita session. Rewrite it in place at the end of each session (never append). Stories
behind each line: `grep` the date or topic in [vita-history.md](vita-history.md). Durable facts: [vita-research.md](vita-research.md); `SR_*`
variables: [debug-variables.md](debug-variables.md). Everything that is not the Vita: the author's [STATE.md](../../STATE.md).

**Branch of the fork:** `vita`, on the author's v0.16.5 (`9ae74da7`), measured on the Vita.

## Rules for the port

- Before every commit and push: no game file in the change, and none in the repository (CLAUDE.md rules 1-2). The built app (.vpk) holds game code:
  never published or shared.
- GitHub's own check (`no game data`) is red here, as on the original repository: its `--history` step meets old versions of the project's pictures.
- `vita/tools/check_separate.py` must say 0: the other versions compile the author's text.
- Vita code (graphics, controls, sound, saves, files) stays apart from game code, so that a decompilation could reuse it.

## Where it stands (PCH-1101, 3.65, CPU 500 / GPU 222; details: vita-research.md)

- **Speed with the full picture, 30 fps mode: 76 % (1P demo, 22.8 fps) and 75 % (2P demo, 22.6 fps)** [tested 2026-12-28 on `vita-main`, one run; the
  two runs before the merge gave 71 / 77 % and 75 / 73 %]. The game thread is the limit: 20.9 / 20.6 ms per step, 16.7 needed. Sending ~5-9 ms, GPU ~20-24 ms per frame.
- **Merged with v0.16.5** on `vita-main`: both PC builds give the same 11,306 RAM hashes and 74 captures; both demo races run to the end on the Vita [tested, runs 54 / 55].
- **The Vita's code is apart** (2026-12-28): `VITA_PORT`, `vita/src/runtime/`, `gcrecomp.py --vita`. The other versions compile the author's text
  (`vita/tools/check_separate.py`: 0 files differ); normal PC build: 11,306 RAM hashes and 74 captures identical [tested on the PC].
- The fast recompiled code is the Vita build's default now (same files as the variant tested on the Vita). The site list is local.
- Stages 1-5 (kept geometry, compact vertices, first picture): **done**.
- Stage 6 (textures, materials): tested on the Vita. Constant alpha in two passes works; the gate (no shader compiled in a race) is met [tested, run 55]. The title menu's flicker is gone (`flat_depth`; 24 captures in a row
  without holes, run 52) [confirmed].
- **Debug switch:** `SR_DEBUG=1` in env.txt; logs, captures and the queue of runs are in `debug/`. Off by default. On: tested on the Vita (run 54). Off: tested on the
  Vita (a start from the icon, both demos, no crash; the frame rate is then Auto, which aims at 60, not the 30 fps mode of the test runs).
- **The app closed in the 1P race (run 52)**: the author's new slow-game reports each took a thread whose 4 MB stack was never given back. Threads
  are detached now and the reports are off here: fixed [tested, runs 54 / 55].
- App: name "Sonic Riders", icon and LiveArea from `setup/icon.png` (fan art by cedry2kio): **accepted** on the Vita (2026-12-28). Restart the console
  before installing: the first try failed with an error and a power-off, the same pictures went in after a restart [cause likely the state of the console].
  A LiveArea is not registered when it comes in an update of an app without one (`ur0:appmeta` got only the icon): delete the app, then install [confirmed].
- **Indirect textures** (the water of the 2P demo was missing): written into the generated shaders. On the PC they give the original's picture on the
  whole water stretch (9 captures, at most 0.2 % of the values off by more than 4). **Accepted** on the Vita (2026-12-28, seen in runs 56 / 57). `materials.bin` is a new version.
- **Auto against 30 fps mode** (runs 56 / 57, one each, 500 MHz): 30 fps mode 71 / 71 % (21.4 / 21.3 fps), Auto 77 / 83 % (17.4 / 18.9 fps). Auto stays the default for now.
  The 30 fps mode was 76 / 75 % in run 55: the loss is in the game thread (undrawn steps too, 1P without water too); sending per material and GPU time are
  the same. Spread between runs or the moved code [open]: repeat the same program before blaming a change.
- **Controls** (`vita/src/input_vita.c`): the PS5 port's layout, L / R = L / R, Z on Select. **Tested** on the Vita (2026-12-28: menus and one whole race, no button reported wrong); no settings menu yet.
- **Mode Select had no list of modes on the Vita**: its rows are full-format draws (the author's additions move them), which the Vita left out. They are made
  compact at the end of the frame now (`gx_vc_pack`). On the PC the pictures are the same as the shared renderer's, bit for bit [tested]; **not run on the Vita**.
  With an empty card every mode opens on the PC. The Online row is hidden on the Vita (user decision, 2026-12-28), as on
  the Switch 2: online play was never tried there.
- **Button icons** (`vita/src/runtime/button_icons.c`, pictures by `vita/tools/button_icons.py`), painted over the game's sheets when they are decoded:
  - Cross, Circle, Triangle (menu bar, Player Entry, BOOST): seen right on the Vita by the player (2026-12-28).
  - Left stick, L and R (turn the stick, move it in a rival's wake, stick + R in a corner): seen right on the Vita by the player (2026-12-28).
  - Texts that name a button ("Press the A Button") are unchanged.
- Mode Select's list, the five modes and saving (a story mission kept after a restart): right on the Vita, reported by the player (2026-12-28).

- **Videos** (`vita/src/runtime/movie.c`, hooks in `vita/hle.txt`): the movie player's inner loops are native. **Tested** on the PC: every byte as the game's code
  (`SR_MOVIECHECK=1`: opening movie, the previews of Normal Race), half the processor time during the opening movie. On the Vita (2026-12-28): better, the
  opening reaches its end, but pictures are still skipped, there and in the menus (player's report, no numbers).
  Then a NEON path for the pictures' unpacking (`gx_texture.c`): colours right, still skipping. Measured there (500 MHz, log of 2026-12-29): only ~9 of the 24 pictures a second
  reach the screen. The game's core has no idle time during the movie (0.6 ms per frame), so the player drops pictures: the decoding itself is too slow.
  Then native bit stream reading, and the transform, the block writers and the colours shared by the three cores: **21.6-24 of 24** (500 MHz, 2026-12-29), 40-45 drawn frames a second. **Accepted for now** (2026-12-29).
  Other movies (opening story, tutorial, menu previews) have 30 pictures a second. Plan B: Sony's `SceAvPlayer` with movies converted to H.264 on each user's PC (not chosen: lossy, FFmpeg
  in the setup, ~2 MB of memory free).
- **Black sides** (`gxm_vita.c` present): cleared in every frame; PSVshell's counter stayed in the buffers. **Accepted** on the Vita (2026-12-29). Chosen: plain black, no picture.

- **Race speed** (500 MHz, Auto, 2026-12-29): 83 / 85 % (1P / 2P demo) before, now 93 / 89 % and 89 / 94 % in two runs (20-21 drawn frames/s). Approximate: the demo race differs from run to run. Eight of a race's
  heaviest functions are native (`vita/src/runtime/collide.c`): the PC's RAM is the reference's in every step [confirmed].
- **Over the same race** (`SR_DETCLOCK=1`, every step drawn): now 23.0 / 25.3 ms a step (1P / 2P), 26.7 / 27.7 before the native functions; runs repeat within 0.02 ms [confirmed]. Use this to compare versions,
  not as the real cost: the fixed clock mixes the sound on the game thread (~4 ms a frame).
- **Smoothness before speed** (user, 2026-12-29): do not draw fewer frames to gain speed.

## Next

Icons, sound: done. Next (user, 2026-12-29), in this order: the remaining videos (3), full-screen 16:9 (4), race speed (1). Much is left to optimise.

1. Speed: 13-14 % short on average, more in the heavy stretches. Rank functions with the exact profile only (`RECOMP_PROFEXACT=1`). The GX FIFO stores
   (~9 % of a drawn step) were tried twice without a gain (vita-history.md). The profile is flat now, so
   only things that help all code are left (the game's core is busy with the game alone, ~90 % speed): compiler options do not (-O2 Thumb is the best); packing the hot code gives ~1 % and waits for the end. Compare versions with `SR_DETCLOCK=1`, without `SR_DET_SKIP` (freezes). Rest of stage 7: copies of the picture (speed blur), exact scissor, HUD.
2. Sound: output implemented (`vita/src/audio_vita.c`, BGM port at 32 kHz, `SR_NOAUDIO=1` turns it off), runs on the console without costing race speed; accepted by the user (2026-12-29). Decision: when there is not enough time the sound is cut, never delayed or slowed; the queue stays short.
3. The videos: the heavy scenes of the opening (21.6 of 24), the menu previews, and the story and tutorial movies (full size, 30 pictures a second; not measured). The game's core is
   still full: bit stream reading 21 %, colours 8 %. Measured (of 30): preview 30, story 28-30, tutorial 28-29, title 24 of 24 (the helper cores also read the predictions). Open: the sound runs dry about once a second in them (vita-history.md).
4. Full-screen 16:9 and native 960x544.
