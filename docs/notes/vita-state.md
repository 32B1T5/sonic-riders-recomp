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
  material at the end of the 2P race, now in the list. **Implemented, not run on the Vita**: the title menu's flicker (`flat_depth`) and the shaders
  that were compiled again at every start (6.6 s).
- App: name "Sonic Riders", icon and LiveArea from `setup/icon.png` (fan art by cedry2kio): **implemented, not installed yet**.

## Next

1. A Vita run of `vita-main`: name, icon, LiveArea; speed against 75 / 73 %; menu frames 2100-2115 and 2400-2415 without holes; start-up time; no
   "was not ready" line in the races (stage 6's gate).
2. Stage 7: copies of the picture (speed blur), exact scissor, videos, HUD. Then sound, controls, saves.
3. Speed: ~1.4x to go in 1P. Hand-written versions of the heaviest drawing functions; the switches as the Vita default.
4. Later: PlayStation button icons (from the Xelu pack; layout: vita-research.md, "Controls"), full-screen 16:9 and native 960x544.
