# Sonic Riders for PS Vita

A PS Vita port of [teclilla18/sonic-riders-recomp](https://github.com/teclilla18/sonic-riders-recomp) (the static recompilation of
Sonic Riders, GameCube, USA). It lives in this fork only; the original project doesn't ship or support it.

**Status: in development, still a lot to optimise.** Races can be played from the menus, with sound, controls and saves. The game's demo races average 89-97 % speed,
with about 20-22 drawn frames per second and the CPU at 500 MHz. State and next steps: [docs/notes/vita-state.md](../docs/notes/vita-state.md); design and
measurements: [vita-research.md](../docs/notes/vita-research.md); dated sessions: [vita-history.md](../docs/notes/vita-history.md).

## What is where

| | |
| --- | --- |
| the shared runtime (`runtime/src`) | used as it is; the Vita's few changes there stand behind `VITA_PORT` or `__vita__` |
| `src/` | the console's side: `platform_vita.c` (files, time, threads, memory), `gxm_vita.c` (the renderer), `null_vita.c` (frame queue), `audio_vita.c` (sound), `input_vita.c` (controls), `fault_vita.c` (accesses that hit a device) |
| `src/runtime/` | files that take the place of the shared ones with the same name (`gx_fifo.c`, `gx_render.c`, `gx_texture.c`), and what only the Vita has: kept geometry (`gx_vcache.c`), one small shader per material (`gx_material.c`), native versions of heavy game functions (`collide.c`, `movie.c`) |
| `include/` | headers the VitaSDK lacks: `threads.h`, a stand-in `SDL.h` |
| `tools/` | `livearea.py` (icon and start page from `setup/icon.png`), `check_separate.py` (are the other versions unchanged?), `codecost.py`, `fault_test.py`, `gxmbench/` |

The target itself is in `configure.py`, like the PC, Switch and Android ones; the cheaper translated code is `tools/recomp/gcrecomp.py --vita`.

## Building

It needs [VitaSDK](https://vitasdk.org) with the kubridge package, the kubridge plugin on the console, and the files the
[normal setup](../docs/BUILDING.md) makes from **your own Sonic Riders (USA) disc image**.

```sh
python configure.py --target vita --vitasdk <VitaSDK folder>     # then: ninja  ->  build/vita/sonicriders.vpk
python configure.py --target host ... --vita-port                # the PC program with the Vita's code, to test without a console
```

The built app holds game code translated from your disc. It stays with you: never share it.
