# State of the `vita` branch (2026-12-28)

Read this at the start of every session. Rewrite it in place at the end of each session (never append). Stories
behind each line: `grep` the date or topic in [docs/HISTORY.md](docs/HISTORY.md). Durable facts (addresses, `SR_*`
variables, procedures): [docs/REFERENCE.md](docs/REFERENCE.md) (index of `docs/notes/`).

**This branch is only for the PS Vita.** It left `main` on 2026-11-06; for the PC, Switch, Android and online play read `main`'s
STATE.md, which is newer than anything that stood here.

## Rules for this branch (the fork owner)

- Before every commit and push: no game file in the change, and none in the repository (CLAUDE.md rules 1-2). Whole history of `main` and
  `vita` checked 2026-12-28 (8,388 file versions against every file of the disc): none.
- GitHub's own check (`no game data`) is red on every push here, as on the original repository: its `--history` step meets the author's
  pictures (old versions, and `main`'s, which this branch's list does not know). This fork's own commits: 147 file versions, 0 refused.
- Before any pull request to the author (none is planned; the port is for the owner's own use): merge the newer `main`, run
  `tools/vita/check_separate.py` against it, build Switch and Android, build from a fresh clone, say that an agent wrote it.
- The app (.vpk) holds game code and pictures: never published or shared.
- The Vita is used only after the owner says yes, each round: test app files, open / close the app, fetch results. Captures stay local.
- Vita code (graphics, controls, sound, saves, files) stays apart from game code, so that a decompilation could reuse it.

## Where it stands (PCH-1101, 3.65, CPU 500 / GPU 222; details: docs/notes/vita-research.md)

- **Speed with the full picture, 30 fps mode: 75 % (1P demo, 22.5 fps) and 73 % (2P demo, 21.9 fps)** [tested 2026-12-28, one run; the run before
  gave 71 / 77 %]. The game thread is the limit: 21.1 / 21.6 ms per step, 16.7 needed. Sending ~5-9 ms, GPU ~20-24 ms per frame.
- **The Vita's code is apart** (2026-12-28): `VITA_PORT`, `runtime/src/vita/`, `gcrecomp.py --vita`. The other versions compile the author's text
  (`tools/vita/check_separate.py`: 0 files differ); normal PC build: 11,306 RAM hashes and 74 captures identical [tested on the PC].
- The fast recompiled code is the Vita build's default now (same files as the variant tested on the Vita). The site list is local.
- Stages 1-5 (kept geometry, compact vertices, first picture): **done**.
- Stage 6 (textures, materials): tested on the Vita. Constant alpha in two passes works; the gate (no shader compiled in a race) was missed by one
  material at the end of the 2P race, now in the list. **Implemented, not run on the Vita**: the title menu's flicker (`flat_depth`) and the shaders
  that were compiled again at every start (6.6 s).
- App: name "Sonic Riders", icon and LiveArea from the player's disc: **implemented, not installed yet**.

## Next

1. One Vita round (ask first; the owner installs the new .vpk): name, icon, LiveArea; menu frames 2100-2115 and 2400-2415 without holes; start-up
   time; no "was not ready" line in the races (stage 6's gate).
2. Stage 7: copies of the picture (speed blur), exact scissor, videos, HUD. Then sound, controls, saves.
3. Speed: ~1.4x to go in 1P. Hand-written versions of the heaviest drawing functions; the switches as the Vita default.
4. Wishes of the owner: PlayStation button icons (the disc holds PS2 cross, triangle, circle), full-screen 16:9 and native 960x544.
