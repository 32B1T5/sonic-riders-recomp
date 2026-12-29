# History of the PS Vita port

Dated sessions of the Vita port, oldest first; everything else is in [HISTORY.md](../HISTORY.md). Add new entries at the end. State:
[vita-state.md](vita-state.md); durable facts: [vita-research.md](vita-research.md).

Legend: **[confirmed]** = verified directly; **[likely]** = strong evidence, not proven; **[uncertain]** = guess / needs work.

## 2026-12-27: Vita stage 1: how much decoded geometry repeats (PC measurement, fork)

- Question: is a cache of decoded vertices worth building for the Vita, and can the game's cache flushes keep it right?
- **Implemented:** `SR_GEOSTAT=1` (runtime/src/geostat.c, hooks in gx_render.c, di.c, dsp.c, perftest.c) and the
  `RECOMP_DCNOTE=1` recompile switch; default recompiler output compared with the old one: identical, 38 files.
- **Tested (PC, two demo races, 1,800 steps each):** same list and content as the last step 76.5 % of vertices in 1P,
  64.1 % in 2P; ~90 % in both with repeats inside a step; changes no flush announced: 0. Control run without the flush
  hooks reported every change as unannounced [confirmed for these scenes].
- Unproven: any speed gain (nothing ran on a Vita), other tracks and modes, the order of flushes and draws with the
  GP thread on. Numbers and limits: docs/notes/vita-research.md.

## 2026-12-27 (afternoon): Vita stage 2: the probe runs on a second Vita (PCH-1101)

- The `vita` branch no longer linked (main.c called the desktop-only platform_bug_report): fixed.
- **Tested (hardware, CPU 444 / GPU 222, one run):** boots, loads the ISO, finishes both demo races: 39.1 / 37.4 ms game
  time per step. Table: docs/notes/vita-research.md. Not done: 500 MHz runs, RAM hash against the PC.

## 2026-12-27 (evening): Vita stage 2 done: 500 MHz baseline and RAM identical to the PC

- **Tested (hardware, CPU 500 / GPU 222, three runs):** game 35.6 / 31.9 ms per step (1P / 2P), GP thread 46 / 35 ms.
- **RAM hash against the PC:** differed from step 347 (host-clock backstop on a slow machine; new `SR_DETSTRICT=1`), then
  in one or two words from step 3950. RAM dumps showed an integer turned into 0: the Vita's threads start with the FPU
  flushing denormals to zero. Fixed in platform_vita.c; 1,131 of 1,131 compared steps now match [confirmed].
- New: test queue `env.<n>.txt`, `SR_RAMHASH_EVERY`. Unproven: speed after the FPU fix, anything outside the two demo races.

## 2026-12-27 (night): Vita stage 3: display lists kept converted, compact vertex (PC)

- **Implemented:** gx_vcache.c keeps converted display lists (12-24 bytes per vertex instead of 160) until the game flushes
  or a device writes their memory; ~89 % of the race vertices are reused. On for the Vita, off elsewhere.
- **Tested on PC:** 0 mismatches in ~815 M vertices compared, guest RAM identical in 11,306 steps, 268 captures identical to
  the build before (demo races on / off / 16:9, menus and a Normal Race) [confirmed]. The control build without flush notices fails.
- The Vita build links; nothing was sent to a console. Unproven: any speed gain, other tracks, story mode, 3-4 players.

## 2026-12-27 (late): Vita stage 4: kept vertices measured on the console

- **Tested (hardware, CPU 500 / GPU 222, three runs each way):** GP thread -28 % in both races (1P 47.9 -> 34.6 ms, 2P 37.8 ->
  27.3 ms per drawn frame), game step unchanged [confirmed]. 1P is 1.6 ms over the plan's 33 ms.
- The test queue takes `env.1.txt` to `env.99.txt`.
- Unproven: where the remaining ~7.6 us per draw go; anything with a picture.

## 2026-12-27 (night): Vita extra round: texture lookups

- **Found with** a sampler of the GP thread (`SR_GPPROF=1`): a third of its time was looking up and hashing textures, repeated for
  every strip of an unchanged state.
- **Fix:** the last draw's textures are reused until a BP write or a new frame; texture bytes are sampled only after a change
  notice, with the full hash every 16th frame kept as a net. `SR_TEXKEEP=0` turns it off.
- **Tested (hardware, CPU 500 / GPU 222, three runs each way):** GP thread 1P 32.6 -> 22.8 ms, 2P 27.7 -> 19.0 ms per drawn frame
  [confirmed]; game step and fps unchanged. PC: 0 mismatches, 124 captures identical.
- Unproven: videos, story mode, 3-4 players; anything with a picture on the Vita.

## 2026-12-27 (evening): Vita stage 5: first picture, and the 30 fps mode measured

- **Wrong until now:** the notes gave the 30 fps mode 33 ms per step. It runs 60 logic steps a second and skips every second
  drawing, so a drawn and an undrawn step share 33.3 ms. Measured (three runs, CPU 500 / GPU 222): 71 ms, 41 % speed [confirmed].
- **Implemented:** gxm_vita.c, the race in plain colours with the game's camera, depth, blending and culling; `SR_SCREENSHOT` on the
  Vita; `[perftest]` splits drawn and undrawn steps.
- **Tested (hardware, one run):** five 1P race frames match the PC by eye; sending 6.9 / 5.3 ms, GPU 8.0 / 7.1 ms per frame (1P / 2P).
- Unproven: split screen not compared; holes in the title screen's panels, cause unknown; no textures, light or effects yet.

## 2026-12-27 (late evening): Vita: cheaper recompiled code

- **Found with** exact block counts on the PC times the Vita machine code (tools/vita/codecost.py): 5.6 ARM instructions per PowerPC one,
  much of it device tests, address masks and CR bytes that nobody needs.
- **Implemented, off by default:** `RECOMP_GQRCONST`, `RECOMP_RAMSITES`, `RECOMP_CRPRIV`: 39 % fewer instructions in the hot files.
- **Tested:** PC demo route identical (11,306 RAM hashes, 74 captures). Hardware, CPU 500 / GPU 222, 30 fps mode: 40-42 % -> 48-52 % speed
  with the first cut [confirmed, two runs each way], 54 % with the second [confirmed, three runs]; -O3 on top
  gives nothing (two runs).
- Unproven: any route but the demo; a listed access that meets a device crashes. ScePerf counters crashed the app at start (removed).
- Still 1.56x to go. About 16-18 ms of a drawn step do not shrink with the instruction count [uncertain]; the 333 MHz run meant to test
  that ran at 500.

## 2026-12-27 (late night): Vita: race at 72 % speed, and a safety net for the cheap memory code

- **Fault handler:** an unchecked access to a device is redone the slow way instead of crashing. The first test passed silently: a system block sat
  where the access should fault. The guest window moved to 0x91000000. Hardware: 0 errors, 11 of 11 faults redone [confirmed].
- **Extra wait:** the 30 fps mode waited for one more retrace after every late frame. Removed on the Vita.
- **Cheaper code, off by default:** short GX pipe stores, CTR in locals, dense jump tables, inline leaf functions, no entry cost.
- **Found on the way:** the new jump tables cost 133 functions their local registers; seen through one dead stack word that differed from the PC reference.
- **Tested:** PC demo route identical (11,306 RAM hashes, 74 captures). Hardware, CPU 500 / GPU 222, 30 fps mode, no renderer: 55 % -> 67 / 71 %
  -> 72 / 72 % speed (1P / 2P) [likely: one run each].
- **Not done, on purpose:** dropping the game's wait for the draw done (~5 ms per pair of steps). A PC check showed the game changes vertices and
  display lists of the last picture right after it. Next: a faster GP thread.
- **GP thread:** a Vita round with `SR_GPPROF=1` put ~65 % of its 1P race time in per-strip work. A whole display list (~16 strips) is now one kept draw
  (`SR_VCLIST`, with kept vertices only). PC with `SR_VCACHE=1`: identical (11,306 RAM hashes, 74 captures, 187 M vertices) [confirmed].
  Vita, two runs each, alternated, CPU 500 / GPU 222: GP thread 18.9 -> 6.9 ms (1P), 15.9 -> 7.3 ms (2P) [confirmed]; speed 70 -> 76 % (1P),
  74 -> 76 % (2P) [likely: runs differ by as much]. The Vita's picture with it was not drawn yet.
- Unproven: any route but the demo; speed with a picture; the handler on a real access of the game. ~1.25x to go.

## 2026-12-28: Vita stage 6, textures and materials (implemented; PC tested; not run on the Vita)

- One small shader pair per material (`gx_material.c`), tested on the PC against the shared shader (`SR_GENSHADER=1`): 74 captures within 0.22 % [confirmed].
  First version: the board trail was wrong (1.6 %); cause: the constant stored alpha was dropped, and the game reads it back.
- CMPR textures handed over as BC1; `gxm_vita.c` draws with textures, lighting, TEV, fog and blending, keeps compiled shaders and the list of
  materials on the card. Links; **unproven on hardware**: the surface read in the shaders, the texture order, speed, video memory.
- Normal PC build unchanged: 11,306 RAM hashes and 74 captures identical [confirmed].
- The disc's archive format is known now, and it holds PS2 and Xbox button icons (notes/vita-research.md).
- **First run on the Vita** (same day): both races with textures, 71 % / 77 % speed (1P / 2P), 21 captures agree with the PC but
  for the speed blur [confirmed, one run]. The compiler refused `FRAGCOLOR`; found on the PC that nearly all those draws do not write alpha, so
  the rest take two passes [PC route: 74 captures unchanged; not run on the Vita].
- The opponents' places differed from the PC: `PPC_NO_ENTER` (reproduced with a PC build that has it) [confirmed].
- On hardware the "Press Start" menu flickers and the opening movie stutters. Not explained yet.
- STATE.md of this branch now covers the Vita only; the rest is in `main`'s.

## 2026-12-28 (later): the Vita's code apart from the other versions, second textured run, icon

- **Apart**: the Vita's changes touch nothing else. `gx_fifo.c`, `gx_render.c`, `gx_texture.c` are the author's again, ours are in
  `runtime/src/vita/`; the rest under `VITA_PORT`; `gcrecomp.py --vita` for the generated code. Normal PC build and PC build with the Vita's code:
  11,306 RAM hashes and 74 captures identical each [confirmed]. Switch and Android: same source text by `check_separate.py`, not built.
- The Vita build did not have the fast recompiler switches (they had been set by hand): now the default, output identical to the tested variant.
- **Second textured run** (runs 50 / 51): 75 / 73 %. One of 12 title-menu captures shows the flicker: pieces of pictures missing along
  tiles. Cause [likely]: 29 pictures at one depth, "less or equal", and the GPU's rounding. Fix `flat_depth`, checked on the PC for side effects only.
- Compiled shaders were refused by our own size check and compiled again at each start: fixed [unproven on hardware].
- App name, icon and LiveArea (`tools/vita/livearea.py`), from the disc image while building; previewed on the PC, not installed.

## 2026-12-28 (night): the author's v0.16.5 merged (branch `vita-main`)

- 1,508 commits of the author since 2026-11-06. Conflicts resolved so that every shared runtime file is the author's text outside `VITA_PORT` /
  `__vita__` blocks (`check_separate.py`: 14 files touched, 0 differ); generated code of the normal build = the author's recompiler's [confirmed].
- The three copies in `runtime/src/vita/` took the author's changes; first try with a wrong base commit lost lines of ours, done again with the
  real merge base. The extras that rebuild the finished picture (own view, wide HUD, gauges) are left out on the Vita.
- PC, demo route: normal and Vita-code builds agree on 11,306 RAM hashes and 74 captures [confirmed]. Five captures differed at first: the new
  start-up tip goes by the wall clock; the same with `SR_NOTIP=1`.
- The Vita's shaders on the PC (`SR_GENSHADER=1`), 14 captures of the 1P race by game step: within 0.24 % [confirmed]. Only the author's new colour lift in
  Metal City (`GX_XR_GRADE`) is missing there: the Vita keeps the original game's colours. No new material on the demo route (23, all in the list).
- Lesson: `SR_SCREENSHOT` counts presented pictures, so a busy PC shifts them. Compare with `SR_SHOTSTEP=1`, or with nothing else running.
- Vita: builds after an `SDL.h` stand-in and a `platform_restart_online` stub. Not run there.
- Icon and LiveArea now from `setup/icon.png`, no longer from the disc. README: a PS Vita section.
- Folders as the author does for the PS5: everything of the Vita's in `vita/` (`src`, `include`, `tools`, README; before: `runtime/src/vita`,
  `runtime/src/platform/vita`, `runtime/include/compat_vita`, `tools/vita`). `VITA_PORT` blocks stay in the shared runtime, as `SR_PS5` does.
- The Vita's state and history moved out of STATE.md / HISTORY.md into `docs/notes/`, so the author's files merge cleanly.

## 2026-12-28 (late night): first Vita run of the merge

- The new `.vpk` did not install (VitaShell: an error, then a power-off on the second try) [cause unknown; the package matches the SDK's samples].
  Tested instead with the new `eboot.bin` in the installed app.
- **Run 52** (captures) closed in the 1P race: `cannot create a thread`. The author's new FPS drop reports (`drop_report.c`) start a thread per report
  and the game is always slow here; our `rt_thread_start` never detached its threads, so each ended one kept its 4 MB stack [likely: out of memory;
  the free memory was not logged, it is now]. Fix: detached threads, reports off on the Vita. The PC runs had left such reports, which was the hint missed.
- Menu frames 2100-2115 and 2400-2407: no holes; 12 captures equal to run 50's [confirmed]. Speed up to the stop like run 50's.
- **Opening movie:** the performance test itself skips it with START at step 1500. In the 30 fps mode it shows ~24.5 of 30 pictures/s; the game
  thread has no idle time (disc 2-3 ms, sound 1.5 ms of ~41 ms per picture), so decoding it in the game's code is the limit [likely]. In capture runs
  (`SR_DETSTRICT`) it falls to ~11 pictures/s.
- **Start-up:** the renderer is ready in 0.3 s instead of 6.8 s, all 53 shaders come from the card [confirmed].
- **`SR_DEBUG=1`** in env.txt switches logs, captures and the queue of runs on; all in `ux0:data/sonicriders/debug/`. Off: one `sonicriders.log`, empty
  or with the error that closed the game. The list of materials moved into `shaders/`.
- **Runs 54 / 55 after the fix:** both races to the end. Speed 76 / 75 % (45.5 / 45.2 steps/s; before the merge 75 / 73 %), no shader compiled in a
  race, menu without holes, all files in `debug/` [confirmed, one run each].
- The racers' places differ from run 50's at four race captures. Cause: the merge. A PC build with `PPC_NO_ENTER` changed in the same way, and run 54
  follows the new PC pictures as run 50 followed the old ones (4-18 % of the values differ, the effects not drawn yet; 26-46 % against the other)
  [confirmed].

## 2026-12-28 (night, 2): app installed, the missing water

- The app is installed with name, icon and LiveArea; how, in vita-state.md. `ux0:data/sonicriders` holds only the game, saves, shaders, mods and `debug/`.
- A start with `SR_DEBUG=0` ran without a crash. Reported there: no water after the metal platform at the start of the 2P demo.
- **Cause:** the generated shaders refused draws with indirect textures. A PC build made to skip them and the copies of the picture lost the same water;
  its log showed the water as an indirect draw without a copy [confirmed on the PC].
- **Fix:** the lookups and the moved coordinates in `gx_material.c`. PC pictures as the original on the stretch [tested]. Unproven: the Vita, and its GPU cost.
- **Runs 56 (30 fps mode) / 57 (Auto):** the water is there [confirmed, seen on the console], no shader compiled in a race, no crash. Speeds and the open
  5 points of the 30 fps mode: vita-state.md. Checked for the loss: sending 26.5 us per material (27.4 before), GPU 22.0 ms (22.3), audio +2.6 %, ARAM copies equal.
- Controls written: a peek at the console's buttons and sticks each time the game asks (`input_get_pad`), started by the render thread. Unproven: all of it on the Vita.
- **First race played on the Vita** (2026-12-28), to the results table, slow but playable [reported by the player]. The list of Mode Select was missing.
- **Cause** [confirmed on the PC]: `gxm_vita.c` skips draws whose vertices are in the full format, and the rows of Mode Select are (tag `GX_XR_MODE_ROW`). The PC gives
  such draws to the shared shader, so no PC picture showed it. New switch `SR_GENONLY=1`: what the Vita cannot draw is left out on the PC as well; it gave the photo's picture.
- **Fix:** `gx_vc_pack` (gx_vcache.c). With `SR_GENONLY=1`, 8 captures of Mode Select and the Online page equal the shared renderer's bit for bit. Demo races: nothing is left out (4 captures
  of the 1P race the same with and without the switch); only the known colour lift of Metal City differs. Unproven: the Vita.
- Replacing the program over FTP: an upload that broke off deleted the old program. It goes to the data folder first, is checked there, then renamed into the app.
- **Button icons:** a dump of the textures of the menus and a race (`SR_DUMPTEX_DOLPHIN`) shows GameCube buttons in three sheets. A search of the disc for the same
  pixels found only the race sheet, not the two menu ones, so it misses some textures: other screens may still show GameCube buttons [open]. Licence: CC0, in the pack's readme.
- **Second try at the send:** the program arrived whole and was renamed into the app. Reported by the player: the list, the five modes, the icons and saving are right; the
  previews at the right of the mode menus stutter like the opening video; the stick and trigger prompts of the race still show GameCube parts.
- **Stick and triggers:** the textures that every race file on the disc shares hold them, in three sheets. Two are painted over (128x128: the stick to turn or move; 256x128: stick,
  R, L); the third (256x64) already shows a stick "L" and flat R / L keys and was not seen in use. In four captures of the 1P demo race 0.4-1.1 % of the values change, only at the icons.
- Comparing captures needs the same switches in both runs: a run with a texture dump and 134 captures differed from one without in 40-56 % of the values; cause not looked into [open].
- **Videos, cause:** the PC's profiler over the opening movie (640x480) puts 78 % of the game's own time in eight small functions: colour conversion 800E0C8C, inverse
  transform 800A98D8, block writers 800B63AC / 800B5D50 / 800B5958, cache flushes 8000B46C / 8000B498 / 8000B4C8 (a loop step per 32 bytes) [confirmed on the PC; on the Vita likely].
- **Fix:** native versions with NEON (SSE2 on the PC). The five colour tables are exactly constant x (value - offset), so nothing is looked up. Checked against the game's code:
  5.1 billion bytes of the opening movie and 0.7 billion in the menu run, none differs. Profiler samples of the game threads over the same steps: 7,588 -> 3,872.
- Demo route: 74 captures as the reference. RAM differs in 31 steps, all during the movie: the transform's work buffer (8022CA80, 288 bytes) and up to 6 words at 801E6F00,
  probably old stack [likely]; none after it. Unproven: the speed on the Vita.
- **On the Vita:** better and the opening reaches its end, but pictures are skipped and PSVshell's counter jumps between 20 and 70.
- **Rhythm, simulated on the PC** (delays added in the colour conversion, the inverse transform and the texture unpacking): the movie has 24 pictures a second, so steps with a
  new picture are heavy and the others nearly free. With 25 ms of unpacking per picture Auto shows bursts (0, 1 or 2 retraces between frames); with 35 ms, 129 pictures of one run are never
  shown; with 8 ms every frame is on time and pictures last two and three retraces in turn, the best there is. The same cause on the Vita is likely, not measured.
- **Fix:** the unpacking (a loop per pixel, a hash of all 1.2 MB) has a NEON path and only the sampled hash.
- **Tried and dropped:** a steady 30 while a movie plays. It holds every fourth picture twice as long, saves none at the heavy loads and slows the game (60 -> 48 steps/s).
- **Black sides:** `present` drew only the 4:3 picture, so an overlay stayed in the buffers; two black rectangles per frame now. Demo route: 74 captures as the reference.
- **On the Vita (2026-12-29, 500 MHz, log on):** sides clean, colours right, videos still skip (counter 40 to 60). `[gxm]`: 20-25 new pictures per 120 shown frames (2.4 s), so ~9 a second, not 24.
  `[perf]`: "no ready thread" 0.6 ms per frame (15-26 ms before the movie): the game's core is full. GP thread 3 ms, sending 1.4 ms, GPU 3 ms per frame: not the limit [confirmed].
  So the unpacking was not the main cause. Ruled out on the PC: the rhythm, and thread switches (~320 a second). Next: the Vita's own profile of the decoder.
- **Vita profile of the opening** (500 MHz): the functions that call the bit stream readers 800B7934 / 800BFFFC and the transform hold ~60 % of the game's core. Per core: the game's 96 %,
  the other two 20-30 % each. The first measuring build stopped at start (4 MB stack for the profiler thread, no memory left); measuring threads now have 256 KB.
- **Native bit stream readers** (MPEG-1 table B.14; codes over 8 bits through the game's own tables): 8.1 million blocks on the PC and 0.8 million on the Vita, no byte differs [confirmed].
  On the Vita ~9 -> ~11 pictures a second.
- **Scalar code in the transform:** GCC 15 turns a float `vcgeq_f32` into four scalar compares (denormals), eight per pair of rows. The rounding now copies the sign bit instead.
- **Colour conversion on three cores:** `800E0C8C` runs once per picture and its rows are independent; two helpers (cores 1 and 2, 64 KB stacks, lowered priority) take rows next to the game thread.
  The Vita's profile charged it to 80010650: it is interrupted midway and the time after that goes to the scheduler [likely].
- Both on the PC: 0 bytes differ, 74 captures as the reference. On the Vita: ~11 -> ~14 pictures a second, 48 -> 57 drawn frames, the player saw it better. Less than hoped, and the game's core is
  still full. Not compared byte by byte on the Vita yet. Next profile not run: the console was asleep.
- `configure.py`: a Vita build with `RECOMP_PROFEXACT=1` keeps the function entry marks, else small functions are charged to their callers.
- **Transform and block writers on the free cores:** a macroblock's coefficients and prediction are copied into batches of 32; any core transforms and writes them, and all are done when the
  picture function 800AEE00 returns. The transform's six outputs are not in the writers' order (matched by address in the work buffer). PC: 1,178 opening pictures and 224 of the menu run are
  the serial decoder's.
- **No gain at first** (14.5 pictures a second): the game's core stood still ~2.4 s of every 10 for a helper paused in the middle of an item by the renderer or the GP thread. Helper priorities
  tried on the Vita: all low 14.5, blocks one step up 15, blocks high + colours low 17, blocks high + colours normal 20 (wait 0.3 s). The last is kept; drawn frames fall (57 -> ~42).
- **Memory is not the cause:** the kubridge window reads and writes as fast as static memory (1.85 / 1.36 GB/s in the cache, 0.6 GB/s read outside it) [confirmed].
- **Slow code from small arrays:** the transform took 3.0 us a block (1,500 cycles for ~380 instructions) with all data in the cache; with the loops unrolled, so that values stay in registers, 1.9 us.
  The coefficients no longer pass from the float unit through an integer register (a long wait on the Cortex-A9).
- **Colours in 16-bit integers:** at most one step of 255 off the game's floats (944 million bytes); small gain. So the 7 captures of the opening movie differ from the reference, the races' do not.
- Result: **21-23.5** of 24 pictures a second. Byte check on the Vita: only the colour steps were reported, charged to other functions; the check now keeps the tolerance with the bytes.
- **The capture test under load:** with 16 busy processes the RAM of every step is as in a quiet run, but captures differ (58 here, 6 with the ordinary PC build): run it on a quiet PC.
- **The macroblock functions natively** (800AC150 clears 1.5 KB of coefficients with 192 single stores and reads six blocks through a function pointer; 800AC0A4 reads the blocks in use):
  vector stores and direct calls. PC: 74 captures the same as before, RAM differs only during the movie, in the blocks that already did. Vita (500 MHz, one run each): **21.6-24.0** of 24 pictures a
  second, 20.7-23.5 before; drawn frames 40-45.

## 2026-12-29: race speed, the heaviest functions natively

- **The older race profiles blamed the wrong functions:** without entry marks, time goes to the last function entered. With `RECOMP_PROFEXACT=1` (run 86) the top of the game's core in the
  1P race is line-against-track collision (8184EDC0, 818BFF54 and their vector helpers), then the object pairs (8184F404), the bent models (8005E77C) and the GX FIFO, 4-5 % [confirmed].
- **Loading floats in pairs** was measured before writing it: about 2 % of a step at best (table in vita-research.md). Not done.
- **`vita/src/runtime/collide.c`:** 8184EDC0, 818BFF54 (collision), 8184F404 (pairs of objects: the kinds read once into a table instead of walking a list of ~317 objects for each looking one),
  8005E77C (models) and 8004D048 (distance). PC: 4.4 million triangle and 93 thousand track calls, 0 bytes differ; RAM as the reference in every step of both races [confirmed].
- **A hole in the byte check:** the game's code runs after the native one on the same memory, so a hit only the native code wrote would have stayed there unseen. The output is put back first now.
  The checks before that (Vita run 89 too) did not cover it; the RAM comparison on the PC did.
- **On the Vita** (500 MHz, Auto, one run each; the first two functions only): 1P 49.9 -> 52.1 steps/s, 2P 51.2 -> 51.5; undrawn step 13.1 -> 12.4 and 12.1 -> 11.9 ms. Within the spread of
  repeated runs (up to ~3 steps/s), so the gain is [likely], and small. Run 89: 0 bytes differ on the Vita.
- **Then the other three on the Vita, and two more functions:** 8189E70C (nearest stretch of the path, with 800664FC inside) and 818508A4 (two moving balls: only the early "far apart" answer is
  native, 153 of 154 calls). RAM as the reference in every step on the PC [confirmed]. Runs of the same program (500 MHz, Auto, steps/s, 1P / 2P): five functions 53.5 / 50.4 and 53.8 / 53.0
  (byte check there: 0 differ), seven 56.2 / 53.2 and 50.8 / 54.4.
- **Why runs differ:** the demo race is not the same race each time (317 to 513 draws a frame at the same point of the 1P one), so all these speeds are approximate. `SR_DETCLOCK=1` gives the same race.
- **`SR_DET_SKIP=1` with `SR_DETCLOCK=1` freezes offline** at the third step (Vita and PC): the game's 30 fps mode waits for two retraces, the fixed clock hands out one per frame end. Without it the game runs [confirmed on the PC].
- **Kept by the user (2026-12-29):** smoothness before speed: Auto still draws at least one step in three.
- **What 818BFF54 is for:** its two callers are in 818BFB44, a racer's path against the wake (turbulence) they follow [likely from the data: two strips per racer]. The whole loop is native now, and so is
  818BF74C (the nearest point of the others' wakes). The normal is made a unit only when the signs do not already tell that the line misses; the distance is worked out only for points that can be nearer.
  PC: 32 thousand calls, 0 bytes differ, RAM as the reference in every step of both races [confirmed]; not run on the Vita yet.
- **The first comparison over the same race** (`SR_DETCLOCK=1 SR_DETSTRICT=1`, every step drawn, 500 MHz): before today 26.69 / 27.68 ms a step (1P / 2P), seven native functions 24.17 / 25.91 and
  24.19 / 25.92. So -2.5 and -1.8 ms, and two runs of one program are 0.02 ms apart [confirmed]. A run takes 5.5 minutes. The wake loops are not in it.
- **With the wake loops native too** (same race, 500 MHz, one run): 23.00 / 25.32 ms a drawn step, so -14 % / -9 % against the start of the day [confirmed].
- **The profile of the same race with every step drawn:** 80025E84 took 9-18 %, but it is only the store of a mail for the DSP: with `SR_DETCLOCK=1` the sound is mixed right there, on the game thread
  (4.07 ms a frame in one stretch), in normal play on another core; it is not in the profiles without the fixed clock [confirmed]. So the times above are too high by the mixing; their differences stand, as every
  version carried it. Without sound and idle, 1P: GX FIFO ~9 % (20 thousand stores a frame), 800630F4 3.7, 8184EDC0 3.5, 8003505C 3.4, the rest below 2.5 each.
- **The link failed for the profile build** ("Cannot allocate 2788 bytes for SCE data at end of segment 0"): the code ended 1,428 bytes before the data, chance alone. `__sce_headroom` now keeps 64 KB free there.
- **GX FIFO, two changes tried and taken out again** (same race, 1P / 2P, 23.00 / 25.32 ms before, one run each): a ring of 512 KB instead of 16 MB with the next lines loaded early 23.00 / 25.40; the ring's
  counter moved for the GP thread every 256 bytes instead of every 32 23.43 / 25.81. Alone, in a timing loop on the Vita, a 32-byte burst costs 0.41 us in the ring (0.11 with the counter moved every 8th) and
  0.05 for the copy in RAM, a barrier 0.03 [confirmed]; why the race got slower is open [uncertain: the GP thread may sleep more and finish later]. Publishing the flushed pages is not it: once in 500-800 bursts (PC).
- **The profile is flat now:** half of a drawn race step is in functions too small to be listed. The profiler goes by the last function entered, so after an interrupt it charges the handler (80030694, 80030760)
  for the interrupted code, and tiny functions (800630F4) for their callers [likely].
- **Hot code packed together** (ld's `--section-ordering-file`, functions in the order of their runs in a race: 99 % of them on 145 pages of 4 KB instead of 225): 22.76 / 25.13 ms against 23.03 / 25.36 for the same
  code linked as usual, one run each; that one is within 0.04 ms of the build before it, so where the code lies hardly moves the numbers by chance [confirmed]. About 1 %. Not in the build: the list
  changes with every function made native, so it belongs at the end of the speed work.
- **Compiler options for the game's code**, same race, one run each, against 23.03 / 25.36 ms for the usual -O2 Thumb: -O3 23.60 / 25.90, ARM instead of Thumb 24.37 / 26.86, -Os 24.26 / 26.90 (10.2 MB of code
  instead of 12.4) [confirmed]. -O2 Thumb stays; neither bigger nor smaller code is better as such.
- **Real speed with the wake loops native** (500 MHz, Auto, normal clock, two runs, steps/s 1P / 2P): 55.5 / 53.6 and 53.5 / 56.2, so 93, 89 % and 89, 94 % (before today 83 / 85 %); 20-21 drawn frames a second
  (18-20 before); a drawn step 27-29 ms, one without drawing 10-11 [confirmed].
- **What fills the game's core in a race:** the game thread 870-905 ms of each second, the game's other threads 70-95: it does not wait. The decode helper (72-112 ms/s, core 1), the mixer (240-263, core 1) and
  the video helpers (41-45 ms/s, cores 1 and 2; what they do in a race is open) are on other cores [confirmed]. Drawn steps cost less with the fixed clock (23 ms with ~4 of mixing); the races differ (up to
  461 against 430 draws a frame), so that is no proof of waste [uncertain].
- **Sound output implemented** (`vita/src/audio_vita.c`): the mixer (core 1) puts its 5 ms blocks into a 128 ms queue and never waits; a thread on core 2 gives them to the BGM port, which takes the
  game's 32 kHz without resampling. It starts with 32 ms collected, plays silence when the queue runs dry, and the log counts dry runs and dropped blocks every 10 s. Tested on the PC only: the queue
  against a simulated port (order kept, stalls, full queue), and the mixer's output in the opening is real stereo sound (peak half of full scale). Builds for the Vita; not run there [uncertain].
  In the earlier race runs the mixer kept 200 blocks a second at 90 % game speed, so the music should keep its pitch and tempo [likely].
- **Sound on the console, one run** (500 MHz, Auto, normal clock): port opened, 0 blocks dropped, the queue ran dry 8 times in 190 s (4 in the first 40 s; each time at least 32 ms are collected again
  before playing). Races 58.2 / 55.5 steps/s (1P / 2P, 97 / 92 %), drawn steps 25.3 / 26.3 ms: no slower than without sound, the difference is within the spread between runs [confirmed]. How it sounds
  is not judged yet; if the gaps are heard, collect more before playing.
- **Sound accepted by the user** ("sounds good"), who prefers that it is cut and stays on time. It does already: in the slowest stretch of that run (48.9 steps/s) the mixer still made 200 blocks a second,
  real time, and the queue cannot hold more than 128 ms [confirmed]. The queue is not made longer.

## 2026-12-29: the other videos, first look (PC only)

- **The disc's 11 movies** (MPEG-1): the title's opening (TITLE_G) is the only one with 24 pictures a second; OPENING, STORY, ENDING (640x480), TUTO_G_E (640x448) and the six menu previews (320x240) have
  29.97. All carry 20-29 KB a picture, the small previews too, so the bit stream costs a preview as much as a full picture and only the pixel work is a quarter [confirmed].
- **Every picture is one slice:** slices cannot be shared between the cores [confirmed].
- **What is left in translated code:** two long ranges (taken for macroblock loops; they are the block copies below), 800B6698-800B78E0 (~1,200 instructions) and 800B10F0-800B2104 (~900), and the picture's loop 800ACAAC (399): 18.4 % of
  the samples in the last movie profile; coefficients 21.5 %, colours 7.9 %. Native loops could save a good part of the 18 % [likely].
- The previews, story and tutorial have not been measured on the Vita since the decoder became native; that comes before rewriting the loops. A scripted route would touch the player's saved game.
- **On the Vita** (500 MHz, one run each, scripted buttons, a separate card file; pictures shown a second): Story Mode's preview 30.0 of 30, the title's opening 21-23 of 24, the story's opening 23.9-25.1 of 30,
  the tutorial 16.5-22.4 of 30 [confirmed].
- **A third coefficient reader:** the previews and the tutorial read their I macroblocks with 800BBDCC, which was still translated (0 blocks counted by the native one, 44-70 thousand a second in the tutorial). It
  differs from 800BFFFC only in the first value: a 7-bit table, times 8. Native now (`movie_coefs_i1`). PC: 1.0 million blocks of the tutorial and 98 thousand of the previews, 0 bytes differ; the demo route's RAM and
  captures as before [confirmed].
- **The tutorial on the Vita with it** (500 MHz, one run each): 16.5-22.4 -> 22.8-25.6 of 30 pictures a second, 19.2 -> 24.1 on average over the same eight stretches [confirmed]. The game's core is still full. The
  sound's queue ran dry 39 times in that run, 23 before; most of it while a video plays.
- **The block copies natively:** the two long ranges are eight functions that take a macroblock's prediction out of an earlier picture: Y 16x16 (800B7280 as it is, 800B6950 half a pixel right, 800B6DC0 down,
  800B6724 both) and Cb / Cr 8x8 (800B1CB4, 800B1598, 800B1984, 800B1468), each written out once per alignment of the source. One routine with vector averages now (`fetch`). 0 bytes differ on the PC
  (over 10 million calls) and on the Vita (its NEON code, 13 reported functions of the player); demo route as before, RAM now differs from the reference in 2 steps, 35 before [confirmed].
- **Gain on the Vita: ~4.5 %** (500 MHz, one run each): story's opening 24.1 -> 25.1 of 30 on average, tutorial 24.1 -> 25.1, title's opening 21.5-22.8 -> 22.4-23.7 of 24 [likely; close to the spread]. Much
  less than their 18 % in the profile, which was older and charges time to the last function entered. Take a new exact profile before the next step.
- **A new exact profile (500 MHz):** coefficients 21-23 % of the game's thread, colours 9 %, 800B5FCC 7-8 % (works out where a macroblock's prediction is and calls the block copies), copies ~8 %, 800B5D50 4-7 %, 800ACAAC 2-4 %.
- **The prediction on the other two cores:** 800B5FCC native (`movie_motion`, with the eight copies inside it) only notes the place in the earlier picture, which is complete by then; the core that transforms and
  writes the macroblock reads it (`motion_read`). Skipped macroblocks go the same way now. If the game's own code has to write one, the predictions are put where it looks for them (`mb_give_back`).
- **Checks:** `SR_MOVIECHECK=1` 0 bytes differ in 4.6 million predictions. New `SR_MOVIEHASH=1` logs a hash of each decoded picture: normal run against check run (the game's own result) on the PC, the title's
  1,293 pictures in a row and the story and tutorial routes equal; the Vita's first 2,283 pictures all among the PC's (its later 822 were not reached on the PC) [confirmed]. Demo route as before.
- **On the Vita (500 MHz, one run each):** story's opening 24.7-26.3 -> 28.3-30 of 30, tutorial 24-26.6 -> 27.8-29.1 of 30, title 22.4-23.7 -> 23.5-24 of 24 [confirmed]. The game's core now waits 125-145 ms/s for the helpers.
- **Open: the sound runs dry more often in the videos**, 128 times in the tutorial run (41 before), about once a second while one plays. Not the mixer (0 blocks started late, longest wait
  0.6 ms): the game is asked for fewer blocks, 192-193 a second instead of 200 (198 before) [confirmed]. The audio clock's thread (dsp.c `ai_thread`, core 2) ran below the helper there; late, it raises two
  interrupts at once and the game answers one [likely]. Its priority and the sound output's are above the helper's now, and the `[audio]` line counts lost interrupts by cause: implemented, not yet run on the Vita.
