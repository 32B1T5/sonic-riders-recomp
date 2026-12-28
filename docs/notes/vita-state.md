# State of the PS Vita port (2026-12-28)

Read this at the start of every Vita session. Rewrite it in place at the end of each session (never append). Stories
behind each line: `grep` the date or topic in [vita-history.md](vita-history.md). Durable facts: [vita-research.md](vita-research.md); `SR_*`
variables: [debug-variables.md](debug-variables.md). Everything that is not the Vita: the author's [STATE.md](../../STATE.md).

**Branches of the fork:** `vita` = the last state measured on the Vita, on the author's code of 2026-11-06. `vita-main` = the same port on the
author's v0.16.5 (`9ae74da7`), **not run on the Vita yet**; it goes into `vita` once it is measured there.

## Rules for the port

- Before every commit and push: no game file in the change, and none in the repository (CLAUDE.md rules 1-2). The built app (.vpk) holds game code:
  never published or shared.
- GitHub's own check (`no game data`) is red here, as on the original repository: its `--history` step meets old versions of the project's pictures.
- `vita/tools/check_separate.py` must say 0: the other versions compile the author's text.
- Vita code (graphics, controls, sound, saves, files) stays apart from game code, so that a decompilation could reuse it.

## Where it stands (PCH-1101, 3.65, CPU 500 / GPU 222; details: vita-research.md)

- **Speed with the full picture, 30 fps mode: 75 % (1P demo, 22.5 fps) and 73 % (2P demo, 21.9 fps)** [tested 2026-12-28, one run; the run before
  gave 71 / 77 %]. The game thread is the limit: 21.1 / 21.6 ms per step, 16.7 needed. Sending ~5-9 ms, GPU ~20-24 ms per frame.
- **Merged with v0.16.5** on `vita-main`: both PC builds give the same 11,306 RAM hashes and 74 captures; the Vita app builds [tested on the PC only].
- **The Vita's code is apart** (2026-12-28): `VITA_PORT`, `vita/src/runtime/`, `gcrecomp.py --vita`. The other versions compile the author's text
  (`vita/tools/check_separate.py`: 0 files differ); normal PC build: 11,306 RAM hashes and 74 captures identical [tested on the PC].
- The fast recompiled code is the Vita build's default now (same files as the variant tested on the Vita). The site list is local.
- Stages 1-5 (kept geometry, compact vertices, first picture): **done**.
- Stage 6 (textures, materials): tested on the Vita. Constant alpha in two passes works; the gate (no shader compiled in a race) was missed by one
  material at the end of the 2P race, now in the list. The title menu's flicker is gone (`flat_depth`; 24 captures in a row
  without holes, run 52) [confirmed].
- **Debug switch:** `SR_DEBUG=1` in env.txt; logs, captures and the queue of runs are in `debug/`. Off by default. **Implemented, not run on the Vita.**
- **The app closed in the 1P race (run 52)**: the author's new slow-game reports each took a thread whose 4 MB stack was never given back. Threads
  are detached now and the reports are off here. **Implemented, not run on the Vita.**
- App: name "Sonic Riders", icon and LiveArea from `setup/icon.png` (fan art by cedry2kio): **implemented; the first install failed** (2026-12-28: an error, code not certain, then a power-off on the second try; the console starts normally). Cause open: the package and its pictures match the VitaSDK samples in every property compared. Read back from the console afterwards: the package is identical, no new crash report, the old app is still installed. It was on the charger, and the 500 MHz profile covers only the test app, so low battery is out and overclocking unlikely.

## Next

1. A whole Vita run of `vita-main` (the old app with the new `eboot.bin`): speed against 75 / 73 %, no "was not ready" line in the races (stage 6's
   gate), files in `debug/`. Then the failed install: name, icon, LiveArea.
2. Stage 7: copies of the picture (speed blur), exact scissor, videos, HUD. Then sound, controls, saves.
3. Speed: ~1.4x to go in 1P. Hand-written versions of the heaviest drawing functions; the switches as the Vita default.
4. Later: PlayStation button icons (from the Xelu pack; layout: vita-research.md, "Controls"), full-screen 16:9 and native 960x544.
