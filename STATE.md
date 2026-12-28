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
- Before any pull request to the author: merge the newer `main`, build Switch and Android (shared files changed: `gx_*.c`, `ppc.h`, the
  recompiler; neither was compiled since), build from a fresh clone, say that an agent wrote it.
- The Vita is used only after the owner says yes, each round: test app files, open / close the app, fetch results. Captures stay local.
- Vita code (graphics, controls, sound, saves, files) stays apart from game code, so that a decompilation could reuse it.

## Where it stands (PCH-1101, 3.65, CPU 500 / GPU 222; details: docs/notes/vita-research.md)

- **Speed with the full picture, 30 fps mode: 71 % (1P demo, 21.4 fps) and 77 % (2P demo, 23.1 fps)** [tested 2026-12-28, one run]. Without a
  picture it was 76 %. The game thread is the limit: 22.2 / 20.4 ms per step, 16.7 needed. Sending ~5-9 ms, GPU ~20 ms per frame.
- Stages 1-4 (kept geometry, compact vertices, their gain): **done** 2026-12-27.
- Stage 5 (first picture): **done**. The title screen's holes (frames 8100, 8700) were not there in stage 6's captures.
- Game logic round: 41 % -> 76 %, with recompiler switches that are still off by default (the RAMSITES list is game-derived and local).
  `PPC_NO_ENTER` moves the interrupts, so the demo's opponents take other places than on a normal PC build (reproduced on the PC; harmless).
- Stage 6 (textures, materials): **tested on the Vita** 2026-12-28, one run: 21 captures of both races agree with the PC in textures and
  colours, but for the speed blur (stage 7). Textures need 5.8 MB at most. Open:
  - The Vita's compiler refused the surface read; blended draws lost their constant alpha and 9 shaders were compiled in the race. New: two
    passes for the ~17 draws per frame that need it: **implemented, PC route unchanged, not run on the Vita**.
  - The owner saw textures flicker in the "Press Start" menu and the opening movie stutter; single captures of the menu are right.

## Next

1. One Vita round (ask first): no "was not ready" line in the races (stage 6's gate), captures of neighbouring menu frames for the flicker.
2. Stage 7: copies of the picture (speed blur), exact scissor, videos, HUD. Then sound, controls, saves.
3. Speed: ~1.4x to go in 1P. Hand-written versions of the heaviest drawing functions; the switches as the Vita default.
4. Wishes of the owner: PlayStation button icons (the disc holds PS2 cross, triangle, circle), full-screen 16:9 and native 960x544.
