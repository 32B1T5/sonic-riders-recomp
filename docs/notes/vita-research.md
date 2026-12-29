# PS Vita port: research (2026-11-03)

**Investigation.** Is a PS Vita port of the Sonic Riders recomp realistic? From public guides, GitHub pages and
news, read 2026-11-03; nothing here was tested by us. Estimates are marked [uncertain]. The user owns a modded
PCH-2000 (Slim); its firmware and installed plugins are not known yet. Index: [REFERENCE.md](../REFERENCE.md).

## Verdict (short)

- **Memory: fine.** Guest MEM1 (28 MiB backed) + ARAM 16 MiB + ~20 MB of code fit easily in the Vita's
  512 MB RAM / 128 MB CDRAM. One change needed: the guest window is a 512 MiB sparse reserve (locked cache at
  `0x20000000`); the Vita has no cheap sparse reservation, so the locked cache must move next to MEM1.
- **CPU: the blocker.** Estimated game thread 50-90 ms per step at 444-500 MHz [uncertain] (see CPU below). The
  game's own 30 fps mode needs <= 33 ms per step; 60 fps is out of reach. Needs 1.5-2.7x less game-thread work.
- **GPU: second blocker.** Busy race views send 5,000-7,000 draws per frame; vitaGL-based ports report per-draw CPU
  cost as the main limit (JK2VITA dropped vitaGL for raw GXM). Our draws would need raw GXM, batching and
  precompiled specialized shaders (no ubershader on an SGX543MP4).
- **Closest precedent:** Xita (Xbox → Vita static recomp, Halo CE) reached 12-20 fps on hardware in September
  2026 and was closed; the Halo work moved to a native decompilation port that reaches "up to 30 fps". Static
  recomps of 2001-era console games on Vita are, so far, slow.
- **Conclusion:** a Vita build that boots and plays slowly is plausible; a full-speed one is not likely without
  large game-thread savings. Worth one cheap probe (below) before any port work.

## 1. Jailbreak / homebrew status (late 2026)

- Last firmware is 3.74. **HENlo** (browser chain, `jailbreak.psp2.dev`) runs HENkaku on 3.65 / 3.68 / 3.74
  without a PC; it does not survive a reboot. Older firmware updates to 3.74 first. (vita.hacks.guide, Oct 2026.)
- **Ensō** (permanent CFW, loads at boot) needs 3.65 or lower; **VitaDeploy** "Quick 3.65 Install" downgrades and
  installs it (preset R+YAMT). iTLS-Enso adds TLS 1.2 for online use.
- Storage: **YAMT** (SD2Vita, 3.60/3.65 + Ensō only) or **StorageMgr** (psvsd, PS TV USB). PCH-2000 has 1 GB
  internal `imc0:`; PS TV and PCH-2000 count as the same as the 1000 for homebrew.
- Plugins load from `ur0:tai/config.txt` (taiHEN): `*KERNEL` for `.skprx`, `*main`/`*TITLEID` for `.suprx`.
- **libshacccg.suprx** (the shader compiler from the PSM runtime, extracted and decrypted on the console) is needed
  by any vitaGL homebrew that compiles shaders at run time (installed via VitaDeploy or the ShaRKF00D app).

## 2. Toolchain

- **VitaSDK** (GCC for ARMv7-A, hard-float by default; a soft-float `vitasdk-softfp` also exists, used by
  repentogxm). CMake helpers build `eboot.bin` (`vita-elf-create` → `vita-make-fself`), `param.sfo`
  (`vita-mksfoex`) and the `.vpk` (`vita-pack-vpk`, a zip). Install: VitaShell opens the `.vpk`; during
  development, upload only `eboot.bin` into `ux0:app/<TITLEID>/` over FTP.
- `kubridge` (kernel helper) gives user apps extra memory mapping and exception handlers; repentogxm loads its
  recompiled code at a fixed address through it.
- **Overclock: PSVshell** (Electry; PSVshell+ fork): CPU steps up to 500 MHz, GPU (ES4) up to 222 MHz, bus 222.
  An app may also set clocks itself (`scePowerSetArmClockFrequency(444)` is the common, Sony-allowed maximum).
  500 MHz reported fine by users but drains the battery; LOLIcon (2018) reached 494 MHz. Treat **444 MHz as the
  safe default**, 500 as optional; state clocks with every hardware number (as for the Switch).
- Crash dumps: `ux0:data/*.psp2dmp`, read with `vita-parse-core` against the ELF.

## 3. Graphics

- **GXM** is the native API: command lists, explicit memory (CDRAM/phycont), shaders as `.gxp` binaries.
- **vitaGL** (Rinnegatamante): OpenGL ES-like layer on GXM. Shaders: Cg compiled at run time by libshacccg (via
  vitaShaRK), experimental GLSL→Cg translation (`HAVE_GLSL_SUPPORT=1`), file shader cache
  (`HAVE_SHADER_CACHE=1`), or precompiled GXP. Pools (CDRAM, RAM, phycont, circular/immediate, uniform) are
  sized at init; Celosia shrank them to free 29 MB and gives each render target a shared scratch depth buffer.
- No published draw-call ceiling. Port write-ups: JK2VITA moved off vitaGL to raw `sceGxm` (static world vertex
  buffers in GPU memory, only indices per frame, uniforms resolved outside the per-draw path); Ship of Harkinian
  needed an "over-optimized" vitaGL setup and got up to 300% from optimisations; repentogxm hits 33-34 fps at
  ~78 draws/frame in dense rooms (CPU-bound, Lua). Disabling vitaGL's vblank wait and MSAA helps; scissor avoids
  overdraw; Zenonia went 20-24 → 30 fps partly by raising GPU/bus clocks.
- **For our GX shader:** the ubershader (runtime TEV loops) is far too heavy for the SGX. We would need the
  specialized-shader path only, translated to Cg (our GLSL rules already avoid dynamic indexing, which helps), and
  compiled ahead: either libshacccg at first run with a persistent cache, or a prebuilt set of GXP keyed by the
  shader key (the keys are game-derived facts: generate them on the user's console, never ship them).
- Resolution: GameCube native 640x480 is below the screen's 960x544; render at ~640x448 (or 720x408) and scale.

## 4. Existing ports and recomps on Vita

| Project | Kind | Status / numbers | Memory / tricks | Game files |
|---|---|---|---|---|
| [Xita](https://github.com/Xita-Project/xita) | Xbox → Vita static recomp (x86 → C), D3D8 + DirectSound runtime | Closed; Halo CE campaign on hardware, 12-20 fps (Sep 2026 tester builds) | NV2A combiners → shaders by generator; function-by-function checks against the original | own copy |
| [Halo CE Vita](https://www.gamebrew.org/wiki/Halo_CE_Vita) (BirchWoodGod) | native port from the OpenCE decompilation | v1.1.0 (2026-10-15), campaign "up to 30 fps" | D3D → GXM translation | own copy |
| [celosia](https://github.com/HenryKun55/celosia) | Shadow of the Colossus (PS2) static recomp (PS2Recomp) + decomp | Vita build runs, 18-25 fps in Vita3K only; 30 fps cap | patched vitaGL, pools resized, hot-code order file, RAM-ring logging (per-line log writes cost ~5 ms/frame), "sacrifices" | own disc to `ux0:data/celosia/disc/` |
| [repentogxm](https://github.com/0xl0cal/repentogxm) | Isaac Repentance, PC x86 → C → ARM | v0.1.1-alpha (2026-09-07); 60 menus, 33-60 in game | 81 MiB heap, code at fixed address via kubridge, vitaGL + OpenAL, needs libshacccg | own PC copy (hash-checked) |
| [Ship of Harkinian Vita](https://github.com/Rinnegatamante/Shipwright), 2ship2harkinian | N64 decomp ports | released; MM 1.0 in Apr 2026 | libultraship memory overhead, heavily tuned vitaGL | own ROM → OTR |
| [AstraRecompish](https://github.com/ChatProductions/AstraRecompish) | PS2 → Vita recomp research | no playable retail game | | |
| [vitarecomp](https://github.com/Tzeentchnet/vitarecomp) | the other way: Vita ARM → C for PC | not a Vita target | | own dump |

No GameCube or PowerPC static recomp targets the Vita (none found). Every project above makes players supply their
own game files, as we do.

## 5. CPU estimate [uncertain]

- Vita: 4x Cortex-A9 (3 usable by apps), 333 MHz default, 444 max allowed, 500 with PSVshell; VFPv3 + NEON
  (single precision only in NEON), small caches, slow LPDDR2.
- Our game thread: 13.5 ms/step on an overclocked Switch (A57 at 1785 MHz, perf test 2026-10-30), 15-21 ms per
  frame at stock 1020 MHz in busy views; ~5 ms on the S23 Ultra; 2.4 ms on the PC. It includes GX FIFO decode and
  draw translation, not only game logic.
- A Cortex-A57 does roughly 1.6-1.9x the work of an A9 per clock (DMIPS/MHz and SPEC-like figures). From the stock
  Switch numbers: 15-21 ms × (1020/444) × ~1.7 ≈ **60-82 ms at 444 MHz**, ~**52-73 ms at 500 MHz**. Memory latency
  on the Vita likely makes it worse.
- **30 fps** with the game's own 30 fps mode (`8021BB7C`): the logic still runs 60 steps a second and every second step skips drawing, so
  one drawn and one undrawn step **together** have 33.3 ms (corrected 2026-12-27; measured below). 60 fps is out of reach. Sources of savings to check: move GX FIFO decode/draw building off the
  game thread to cores 1-2 (Celosia and repentogxm both split threads this way), the recompiler's ARMv7 code quality
  (32-bit host: 64-bit helpers in `ppc.h` cost more), fewer particles/effects, 1P only.
- 2-4 player local split screen: not realistic (4P already needs 17-19 ms on the overclocked Switch).

## Controlling the Vita from this PC (like switch-remote)

- **vitacompanion** (devnoname120): user + kernel plugin. FTP on port **1337**; commands on TCP **1338**:
  `launch <TITLEID>`, `quit <TITLEID>|all`, `press` / `release` (buttons, sticks, touch), `screen on|off`,
  `nosleep`, `reboot`, `promote <dir>`, `wait 100ms`, chained with `;`. Example:
  `echo 'press cross; wait 100ms; release cross' | nc <vita-ip> 1338`. Upload: `curl -T eboot.bin
  ftp://<vita-ip>:1337/ux0:/app/<TITLEID>/eboot.bin`. This covers build-upload-launch-press, as switch-remote does.
- **Screenshots:** vitacompanion has none. Options: our own captures (`SR_SCREENSHOT`-style BMPs written to
  `ux0:data/...`, pulled over FTP: the project rule anyway); **udcd-uvc** (xerpi; v1.8 updated 2026-09-16 with
  audio) makes the Vita a USB webcam: the PC can grab frames with ffmpeg over the PCH-2000's USB port; VITA2PC
  streams over Wi-Fi.
- **Logs:** write to a RAM ring and flush to `ux0:data/<game>/log.txt` (Celosia lesson), pull over FTP; or a UDP
  log socket to the PC.
- A small MCP server (like switch-remote) could wrap FTP + port 1338 + USB capture. Not built yet.

## The maintainer's test Vita (checked 2026-11-03 over VitaShell USB, read-only)

- PCH-2000, firmware 3.65 with Ensō; `ux0:` is a ~120 GB card through YAMT (~13 GB free).
- Present: libshacccg (extracted with ShaRKF00D to `ur0:data/libshacccg.suprx`), iTLS-Enso, YAMT, PSM runtime
  driver, AutoPlugin 2, VitaGrafix, VitaShell, crash dumps in `ux0:data/` (so core dumps are on).
- `ur0:tai/config.txt` (read over VitaShell FTP): **kubridge**, **PSVshell**, **lolita500** and NoPowerLimits are
  loaded (two overclockers at once: the probe must log the clocks it actually got with
  `scePowerGetArmClockFrequency` / `scePowerGetGpuClockFrequency`); pngshot (PNG screenshots); kuio. On the card
  but not loaded: **udcd_uvc** (USB screen capture). **vitacompanion: not installed.**
- **vitacompanion 1.08 installed (2026-11-03, user's request):** `version`/`help` answer on TCP 1338, FTP on 1337
  works. A synthetic PS + START took one system screenshot (960x544 PNG in `ux0:picture/SCREENSHOT/`, readable over
  FTP); three more tries a minute later did not [uncertain why]. Use the port's own captures for frame checks.
- VitaShell FTP (SELECT, port 1337) works over Wi-Fi; its connection drops now and then while the Vita stays on:
  retry instead of assuming it is off.

## Suggested probe build (like Android milestone 1)

Goal: measure, on the user's PCH-2000 at 444 and 500 MHz, whether 33 ms per step is reachable, before any renderer
work. Run on hardware only (Vita3K is not a stand-in: it skips DRAM latency and aliases render targets, per Celosia).

1. **V1a, headless core:** VitaSDK `.vpk` with the recompiled game + devices, null GX (FIFO decoded, no draws),
   locked cache moved inside a small window, game data read from the user's own files under `ux0:data/sonicriders/`.
   Replay the `SR_DETCLOCK` det route; report game-thread ms/step and a memory hash per frame compared to the PC
   (also proves ARMv7 correctness).
2. **V1b, GXM microbench:** 7,000 small draws per frame with one precompiled specialized shader, plus libshacccg
   compile time for 50 specialized shaders. Report CPU submit ms and GPU ms at GPU 222 MHz.
3. **Gate:** continue only if V1a is <= ~45 ms/step at 500 MHz (headroom for savings) and V1b submits 7,000 draws in
   <= ~15 ms on a second core. Otherwise stop and record the numbers.
4. Prerequisites: none left on the Vita side (vitacompanion, kubridge, PSVshell, libshacccg all present).

## Probe V1a results (2026-11-04, the maintainer's PCH-2000) [confirmed]

Code: branch `vita` (`configure.py --target vita --vitasdk <tools>/vitasdk/vitasdk`, VitaSDK snapshot 2026-10-15 +
the kubridge package; `vita/src/`). Installed as `SRNP00001` with vitacompanion `promote`; the
user's own disc at `ux0:data/sonicriders/game.iso`; `env.txt` with `SR_PERFTEST=1`.

- Clocks: the probe asked CPU 444 but got **CPU 500 / bus 222 / GPU 222 / xbar 166** (the user's lolita500 /
  PSVshell override it; the log states what was granted).
- Perf test, no renderer (frames recycled), CPU 500: **1P demo** speed 8.9 steps/s, game ms per step mean 52.1,
  median 54.8, p95 82.8; **2P demo** 14.6 steps/s, mean 43.0, median 38.7, p95 81.6. The GX FIFO (GP) thread
  needs 42-51 ms per frame as well. Inside the estimate (52-73 ms at 500 MHz).
- Gate (<= 45 ms/step at 500 MHz): 1P misses, 2P passes. Full speed in the game's 30 fps mode needs ~1.6x less
  game-thread work and the GP thread off the critical path; 60 fps is out of reach.
- Memory: the 512 MiB guest window reserves fine through kubridge (`kuKernelMemReserve`/`Commit`, user's kubridge
  0.3 = bythos14).

Porting lessons (all fixed on `vita`):
- VitaSDK newlib ships `threads.h` without its machine part: `vita/include/threads.h` (pthreads).
- `timespec_get` is declared but missing: defined in platform_vita.c (CLOCK_REALTIME, the clock pthreads uses).
- VitaSDK's pthread works only on threads it created: host threads via `pthread_create`, not
  `sceKernelCreateThread` (crash in `pte_osSemaphoreCancellablePend`).
- **`_Thread_local` is GCC emutls, which runs in single-thread mode (one shared copy) unless `pthread_cancel` is
  linked** (libgcc's `__gthread_active_p` tests it). Symptom: guest thread handoffs deadlock before frame 1.
  Fix: reference `pthread_cancel` (and the pthread calls emutls uses); a boot self-test logs "thread-local check".
- Debugging without a picture: `boot.txt` breadcrumbs, a line-buffered log, the stall watch (`[stall]`, as on the
  Switch), `SR_VITA_STALLCORE=1` (a deliberate crash dump after a stall: every thread's registers and stack).
  Crash dumps are read with a small own script (vita-parse-core's layout: notes MODULE_INFO, THREAD_INFO,
  THREAD_REG_INFO; PC/LR + a stack scan through `arm-vita-eabi-addr2line`).
- Screen: `udcd_uvc` (ur0:tai, *KERNEL) makes the Vita a USB camera "PSVita" but stops USB charging (turned off
  again 2026-11-04; uncomment its line and reboot to capture); one frame with
  `ffmpeg -f dshow -i video="PSVita" -frames:v 1 shot.png` (OBS must not hold the device). Remote PS+START
  screenshots worked once only. Synthetic touch does not unlock the lock screen; `launch` works from it.
- A launch right after a hard restart may silently not start the app; check that `boot.txt` is new.

## Game-thread profile and cheap wins (2026-11-04, session 2) [confirmed unless marked]

All numbers: the maintainer's PCH-2000, CPU 500 / bus 222 / GPU 222 / xbar 166 MHz (granted by the overclock
plugins), `SR_PERFTEST=1`, probe without renderer. Run-to-run spread is ~5-10%.

| Run | 1P demo steps/s | 1P game ms/step (mean / median) | 2P steps/s | 2P ms/step |
|---|---|---|---|---|
| r1 baseline (old behaviour: per-line log flush) | 10.5 | 48.9 / 51.6 | 17.2 | 39.4 / 34.0 |
| r2 cheap wins, -O2 | **21.2** | 40.8 / 33.7 | **22.1** | 40.4 / 30.2 |
| r3 cheap wins, generated code -O3 | 21.6 | 39.7 / 33.1 | 23.1 | 38.5 / 28.9 |

- **The clock was the big cost.** `sceKernelGetProcessTimeWide` costs **682 ns** a call; `rt_ticks()` cost
  **1,299 ns** (a 64-bit division: 32-bit ARM has no divide instruction, `__aeabi_uldivmod`). The renderer's
  `[perf]` timers read it ~10 times per draw (4,000-6,000 draws per race frame): tens of ms per frame on the GP
  thread. Fixes: `rt_ticks` on the Vita = microseconds x 81 / 2 (746 ns); the per-draw timers (`gx_ticks()` in
  gx_render.c) are off on the Vita unless `SR_GX_TIMERS=1`; `sched_interrupts_enabled` reads the clock only
  when the run queue is empty. Clock reads: ~10-13k/s after (logged every 10 s as `clock reads N/s`).
- Log: full buffering (flushed once a second; `SR_LOGSYNC=1` for per-line), no `[hitch]` lines in perf runs
  (they printed a 64-bit counter with `%u`, which garbled the line on 32-bit ARM: fixed).
- Race frames after (r2): GP thread busy 51-65 ms per drawn frame (was 123-145), audio mixing 6 ms/frame (was
  42), Auto pacing ~25 steps/s with ~10.6 drawn frames/s. Throughput is now limited by both threads.
- **-O3** for generated code: +6.5% code, 2 % slower in a race [confirmed 2026-12-29, over the same race]; option
  `configure.py --gen-opt 3`, default stays -O2. **`-mcpu=cortex-a9`**: byte-identical code to the current
  `-march=armv7-a -mtune=cortex-a9` (dropped).
- **Memory base in a register does not pay on 32-bit ARM** (static count on one generated file): plain global
  144.1k instructions; Switch-style asm load 150.3k (re-emitted per block); `const` global 148.2k (more spills).
  Kept the plain global. 64-bit code in the generated game code is rare (carry adds, `mulhw`: cheap on ARM);
  `ppc_cr_pack8` (mfcr) now uses two 32-bit multiplies on ARM.
- Block copy, 2 MB: newlib `memcpy` 463 MB/s, `sceClibMemcpy` 242, `sceDmacMemcpy` 161. ARAM DMA is not a
  cost: the `[perf]` "ARAM DMA N KB in M ms" figures are totals over the 120-frame report (~0.12 ms per frame);
  the game streams 4 KB blocks RAM -> ARAM (SR_DVDLOG).
- Thread-local (emutls) access: 12 ns, not a cost.
- **GX FIFO decode is already off the game thread** (the GP thread, core 2). The game thread's share for pipe
  stores is 4-6% of race samples (`PROF_PIPE`).
- **Profile** (`SR_PROFILE=1`: platform_vita.c samples `g_ppc_cur_fn` every 1 ms from core 1, report every
  10 s or `SR_PROFILE_SECS`), race windows of both demos (r7): flat. PSMTX/PSVEC paired-single routines
  (8004C58C-8004D09C) ~12%; `OSEnableInterrupts` 8.2% (the runtime's interrupt checks run there); GX pipe 5%;
  idle 2%; thread switches 1.2%; then the same hot list as on the Switch (`config/GXEE8P/hot_functions.txt`).
  Next targets: native float versions of the PSMTX/PSVEC routines (bit-exact with the generated code), the
  interrupt-enable path, the GP thread's draw processing (vertex decode writes 160-byte vertices).
- **Hang found and fixed:** with the profiler thread on core 1 the game hung in 3 of 3 runs at a scene change:
  the null renderer stayed in `cnd_wait` after a broadcast (stall dump: GP thread "handing a frame to the
  renderer", renderer waiting, a frame pending). A lost wake-up in VitaSDK's pthread condition variable
  [likely]. Fix: `cnd_wait` in vita/include/threads.h wakes every 5 ms (callers re-check their condition);
  r7 then ran through. Stall dumps now show the GP thread's phase, the decode helper and the null renderer.

## Per-thread CPU, uncached vertex arrays, grouped globals (2026-11-04, session 3)

Same Vita and clocks (CPU 500 / GPU 222). **Run-to-run noise is ~±10% in steps/s** (two runs of one build and
setting: 1P 23.9 and 21.4 steps/s), so single A/B runs below are [uncertain].

- **Per-thread CPU** (`[vita] CPU ms/s by thread start function` every 10 s, from `runClocks`; addresses ->
  names with `arm-vita-eabi-nm` of the same ELF, minus the load offset). Race demos: guest code (game_thread +
  the other guest threads' thread_main) **~980 ms/s: core 0 is saturated**, = ~39-46 ms of CPU per step (that
  includes the game idling in guest code while it waits for the GP). GP thread 390-470 ms/s (core 2), decode
  helper 290-350 and audio mixer 220-330 (both core 1). 30 steps/s needs <= ~33 ms per step.
- **Vertex decode is ~2.4 us per vertex** (SR_GX_TIMERS run: 31,864 vertices in 23 ms on the GP thread + 53 ms
  on the helper; texture lookups 15.6 ms, state snapshots 2.4 ms per 4,381-draw frame). Each vertex is a
  160-byte GxVertex written into a ~5 MB frame array (L2 is 512 KB).
- **Uncached frame vertex arrays** (null_vita.c, default; `SR_VITA_UNCACHED=0` for the heap): what GPU vertex
  memory will be. A/B on one build: 1P 21.3 -> 23.9 steps/s, guest CPU 46.0 -> 40.9 ms/step; a repeat gave
  21.4 [uncertain]. A frame that outgrows its 64K vertices moves to the heap (logged).
- **Grouped entry globals** (gone since the merge with v0.16.5, which keeps separate globals; `PPC_NO_ENTER` skips most of them)
  (`g_ppc_hot` in ppc.h: cur_fn, cur_lr, trace, preempt): one address load per
  function entry instead of four (8 -> 2 instructions), code -0.8%. Speed change not measurable through the
  noise [uncertain]. PC perf test unchanged (full speed, 59.9 fps both demos; a first PC run at 27 fps 2P was the
  PC being busy: an older build gave 43.7 fps then, the repeat 59.9).
- `OSEnableInterrupts`' 8% in the profile is mostly its callers' code (samples go to the last function
  entered); the runtime path there is a few loads. PSMTX/PSVEC code is already register-allocated C; its
  helpers (`psq_load_l` fast path, `ppc_frsqrte`) are cheap. Bigger game-thread gains need recompiler work
  (single-precision values kept as float instead of double + two conversions per operation).

## Probe V1b results (2026-11-04) [confirmed]

`vita/tools/gxmbench/` (own code, `python vita/tools/gxmbench/build.py --vitasdk <dir>`, title SRNP00002,
log `ux0:data/gxmbench/log.txt`). CPU 500 / GPU 222 / xbar 166. One scene of 7,000 draws, 8 vertices each, own
vertex stream + two vec4 vertex uniforms per draw, shaders compiled on the device with libshacccg (SDK 3.0.0):

- Mode A (uniforms + stream + draw): **CPU submit 9.2 ms** (max 9.5), GPU idle 4.4 ms after EndScene.
- Mode B (A + a fragment program switch every draw): **CPU submit 15.7 ms**, GPU idle 5.8 ms after.
- libshacccg: **78 ms per shader** (50 variants in 3.9 s): specialized shaders must be compiled ahead (a
  cache on ux0) or in the background, never on demand in a race.
- Gate (<= ~15 ms submit on a second core): passes with few state changes, borderline with heavy churn. The
  picture was not checked (no textures, small quads): GPU fill cost of real frames is still unknown.
- vitacompanion's FTP refused logins after `promote`; its `reboot` command fixed it. `vita-elf-create` crashed
  (0xC0000374) on this program linked without `--gc-sections`.

## Float-typed locals prototype (2026-11-04, sessions 4-5) [bit-exact; off: no measurable gain]

Goal: on 32-bit ARM every single-precision instruction is double math plus two conversions (to_single). The
existing singleflow.py already knows, per instruction, which FPR halves hold singles (round25 removal) and had an
old `RECOMP_FLOAT=1` that wrote `(double)((float)A op (float)B)`, but GCC kept the locals double (no gain).

- Implemented (tools/recomp): singleflow.py returns per-statement states (single halves before/after, plus a
  fall-off-the-end state) and writes `PPC_SOP(A, op, B)` for + - * / on two known-single halves.
  leaflocal.py (`_FloatHalves`) types a half `ppc_fs` when every read of it is known single: explicit reads,
  write-backs at calls (dirty set), returns (RET_FPR), tail exits, loop-head syncs and falling off the end.
  psq loads into such registers go through `psq_load_lv` (ppc.h). ppc.h: `ppc_fs`/`PPC_SOP` are float with
  `PPC_FLOAT_LOCALS=1`, else double/to_single (the old code). report.txt: "FPR halves in locals: 23050,
  typed ppc_fs: 7727"; 7,150 PPC_SOP; 401 psq_load_lv.
- **Off by default**: `RECOMP_FLOATLOC=1` (recompile) and `-DPPC_FLOAT_LOCALS=1` (compile) turn it on.
- **Bit-exact since session 5** [confirmed]: the PC det route (`SR_PERFTEST=1 SR_DETCLOCK=1 SR_FRAMERATE=0
  SR_RAMHASH=11500 SR_RAMHASH_REF=<baseline log>`) with it forced on: 0 of 11,305 steps differ. The cause of the
  old difference (from step 3547): C does an expression whose operands are all `float` in float, so ps_madd's
  `to_single(a * c + b)` rounded the product to float first. Reads of `ppc_fs` locals are now `PPC_FD(x)` =
  `(double)x` (gcrecomp.py, singleflow.fs_reads); inside PPC_SOP the round trip is exact and compiled away.
  Found with two checking builds (compile without PPC_FLOAT_LOCALS): `RECOMP_FLOATLOC_CHECK=1` (every read of a
  typed local must survive a float round trip, ppc.h `ppc_fs_rd`: no report) and `RECOMP_FLOAT_CHECK=1` (each
  PPC_SOP compared with the explicit float form: no report), which left only mixed expressions. Bisect aid:
  `RECOMP_FLOATLOC_RANGE=<lo>-<hi>` (hex; only functions starting in the range are typed).
- The det-route RAM hash shows an occasional single-step difference in blocks 00000006 (MB 1-2) with old and new
  code alike (more often when runs overlap): harness noise, not a code difference [likely].
- **Vita, same session, CPU 500 / bus 222 / GPU 222** (perf test, game ms per step mean / median): off 1P 38.9 /
  31.9, 2P 36.8 / 28.3; on (two runs) 1P 38.2 / 31.4 and 35.1 / 28.4, 2P 37.8 / 28.7 and 37.4 / 29.7. Game thread
  CPU ~795 vs ~783 ms/s. Within the ±10% noise: **no measurable gain** [confirmed]. Why: double<->single
  conversions in the ELF drop only 64,847 -> 63,225 (-2.5%); GCC already narrows `(float)((double)a op
  (double)b)` to float arithmetic (the base build has ~20,000 f32 ops), and most conversions are loads and
  stores of the register struct's doubles (`c->f[n]`), which typed locals do not touch. Left off by default.
  A real gain would need the struct's FPR halves stored as float where known single (a bigger change).

Audio mixer cheap wins (session 5, runtime/src/ax.c) [confirmed]: `clamp16` takes int32 (the widest product,
int16 sample * uint16 volume, stays under 2^31), ADPCM `scale * raw` in int32, `aram8` reads a cached ARAM base
with a mask (no out-of-line `aram_ptr` per byte), `mix_add` returns at once for volume 0 without a ramp (the pop
value is still set to 0). PC det route: SR_WAVOUT WAV identical to the old mixer (SHA-1 2a0c8b61, 6 runs).
Vita, same session, CPU 500 / bus 222 / GPU 222: `[perf]` audio mixing 7.47 / 7.34 -> 6.63 / 6.54 ms per frame
(-11%), audio thread CPU 215 / 213 -> 194 / 195 ms/s (-9%); game ms per step unchanged (its own thread). With
float locals too (one run): 1P 35.7 ms, 2P 38.4 ms per step, mixing 6.66 ms/frame.
Vita runner (local, build/old/fl/): vita_run.py <eboot> <outdir> (quit all, FTP upload, launch, wait for
"[perftest] done", pull log/json) and vita_sum.py <elf> <run> (scenes + CPU per named thread via nm). One run
(float off) stopped logging at 140 s with no crash dump; the next runs were fine [uncertain why].

## Exact profile and fixed memory base (2026-11-04, session 6)

PCH-2000 at CPU 500 / bus 222 / GPU 222 / xbar 166, `SR_PERFTEST=1`, probe without renderer.

- **Exact-attribution profile**: recompiled with `RECOMP_PROFEXACT=1` (the caller re-marks `g_ppc_cur_fn` after
  each call; 31,169 call sites) and `SR_PROFILE=1`. The 1P race window (log reports during scene 2): flat. Top:
  SelectThread 6.3% (the OS idle loop), REL 818BFF54 6.0%, REL 8184EDC0 5.4%, GX pipe tag 5.0%, 8184F404 2.6%;
  **PSMTX/PSVEC 5.5% in all** (the old "~12%" charged their callers' code to them). The 40 entries per report
  cover only 55% of samples. Boot, loading and menus are 20-70% SelectThread (the guest idle loop spins after
  enabling interrupts once), so whole-run "game CPU ms/s" overstates work outside races; in races it is 2-7%.
  Conclusion: no single routine is worth a native rewrite; only code-generation-wide changes pay.
- **Conversions (item "FPR halves as float")**: weighting each hot function's share by its static instruction mix
  (objdump of the ELF), double<->single conversions are ~2.3% of executed guest instructions (f64 ops 3.4%, f32
  3.5%). Removing all of them is worth a few percent at most: not pursued.
- **Where the time goes per access**: a guest load was `lsr/cmp/beq` (device test) + `movw/movt/ldr` (reload the
  base global) + `bic` + `ldr` + `rev`. GCC reloads the global after every guest store (generated code uses
  `-fno-strict-aliasing`) and after each device-path call. (r1/r13-based accesses already skip the device test:
  `RECOMP_STACKRAM`.)
- **Fixed memory base** (`configure.py --vita-base`, default `0x91000000`, an ARM immediate; 0x90000000 until 2026-12-27): mem_init asks
  kubridge for the window at that address (it honours the request; it was at 0x8E400000 before) and stops if it
  lands elsewhere; ppc.h makes `PPC_MEM_BASE` a constant on the Vita, so an access is `bic; add #base; ldr; rev`.
  Text -0.3%, eboot -4%. A/B in one session, alternating (game ms per step mean / median):

  | Run | 1P | 2P |
  |---|---|---|
  | fixed #1 | 35.1 / 30.0 | 32.2 / 25.8 |
  | global #1 | 36.6 / 30.6 | 35.7 / 27.7 |
  | fixed #2 | 37.6 / 30.4 | 34.6 / 26.3 |
  | global #2 | 39.2 / 32.8 | 37.5 / 30.4 |

  Fixed beat the following global run in all 4 pairs: ~4% (1P) and ~9% (2P) less game time per step [likely: each
  pair is inside the ±10% noise]. Game thread CPU 779 vs ~791 ms/s. PC and Switch unaffected (Vita-only define;
  default recompiler output byte-identical).
- Next ideas from this: the device test on non-stack accesses (3 instructions each) could go if the device range
  of the window (offset 0x08000000) were left unmapped and faults emulated through kubridge's exception handler
  (bigger change, [uncertain] cost of a fault); the game thread still needs ~36 ms vs 33 for 30 fps.
- **Estimate (2026-11-06), decision: start the GXM renderer first.** The device-range idea is much costlier than it
  looked: every GX command goes to the write-gather pipe at 0xCC008000, inside the range, through `mmio_write`;
  the Android logs show **~50,000 pipe stores per race frame** (`[perf] GX pipe: N stores/frame`, up to 51,255).
  With the range unmapped each would fault (at even ~1 us per fault ~50 ms per frame), so faults are only usable
  if the recompiler first sends pipe stores straight to the pipe (base register known from a `lis 0xCC01` in the
  block) and faults catch only the rest; the leftover rate is unknown until built. Expected gain ~5-10% of the
  game thread (3 instructions per access + less register pressure), not measurable before it is all built. The
  GP thread (51-65 ms per drawn race frame) is the bigger gap, and the renderer design decides it. Paused by the
  user the same day before any code.

## How much geometry repeats (2026-12-27, PC) [confirmed for the two demo races]

Question: would keeping decoded vertices save most of the GP thread's decode time, and do the game's cache flushes
say when a kept copy is stale? Measured on PC with `SR_GEOSTAT=1` in the two `SR_PERFTEST` attract races (1,800
steps each), a game recompiled with `RECOMP_DCNOTE=1` (now part of `gcrecomp.py --vita`). Counts only: no speed was measured, nothing ran on a Vita.

| Per game step | 1P (Metal City) | 2P split |
| --- | --- | --- |
| Vertices decoded | 34,630 | 32,472 |
| Display list, same as in the last step | 76.5 % | 64.1 % |
| Display list, same, drawn again in this step | 13.8 % | 25.4 % |
| Display list, changed (positions/normals: animated models) | 6.8 % | 3.9 % |
| Display list, new or same but older | 0.8 % | 0.8 % |
| Immediate draws (HUD, effects) | 2.2 % | 5.7 % |
| Changed with **no** dcbf/dcbst/dcbi or DMA notice | **0** | **0** |
| Same but with a notice (decoded again for nothing) | 1.4 % | 2.1 % |

"Same" = same list address, vertex format, arrays and decoded content.

- About 90 % of the vertices could come from a cache in both races.
- Flush notices found every change; tracking them per 4 KB page is as good as per 32-byte line (2.112 against
  2.071 % wasted in 2P, equal in 1P).
- Control run (normal game, no `RECOMP_DCNOTE`): 0 notices, and every change was counted as "changed, no notice"
  (2,347 and 1,673 vertices per step), so the 0 above is a real 0 and not a blind detector [confirmed].
- The two runs differ (the demos are not deterministic): "same as in the last step" was 76.5 / 77.9 % in 1P and
  64.1 / 71.6 % in 2P.
- Left to decode with a cache (changed, new, immediate, wasted): ~3,800-4,000 vertices per step, so ~9-10 ms of CPU
  at 2.4 us per vertex against ~78-83 ms [uncertain: arithmetic, without the cost of looking up ~4,000 draws].
- Room for every list of a race: roughly 340,000-390,000 vertices, ~55-60 MB as today's 160-byte `GxVertex`, ~12 MB
  at 32 bytes [likely: derived from the new/different counts]. The cache needs the compact vertex.
- Not covered: other tracks, menus, story mode, 3-4 players, a whole race (30 s windows). In normal play the FIFO is
  parsed on another thread, so a cache must keep flushes and draws in order (here the FIFO was parsed on the game thread).

## Kept vertices and the compact vertex (stage 3, 2026-12-27, PC) [implemented; exactness confirmed on PC; speed not measured]

`runtime/src/gx_vcache.c` (how it works: its head comment). Display lists are converted once to a compact vertex (12-24
bytes, 12 formats seen) and reused until a page they were read from is flushed by the game or written by a device.
On by default for the Vita (`SR_VCACHE=0` = the old way), off elsewhere: the GL, Vulkan and deko3d renderers read the
full `GxVertex`, so there the compact draws are expanded again at the end of the frame, for comparisons only.

| Per presented frame, race windows | 1P | 2P |
| --- | --- | --- |
| Vertices reused | 31,189 (88.7 %) | 27,692 (89.2 %) |
| Converted because they changed | 3,033 | 1,657 |
| Converted, new or pushed out | ~200 | ~100 |
| Immediate draws (converted, kept for the frame only) | 722 | 1,574 |
| Copies held | up to 2.6 MB of 16 | up to 2.4 MB |

- **Decoded data:** `SR_DECODECHECK=1` compares every draw, kept ones included, with a fresh reference conversion: 0
  mismatches in ~190 M vertices with the FIFO on the game thread, ~185 M on the GP thread, ~188 M with 1 MB of memory
  (`SR_VCACHE_MB=1`) and ~252 M over title, menus, character select and a Normal Race.
- **Control:** a build that dropped the flush notices gave 13.1 M mismatches in the same route: the check sees stale copies.
- **Guest RAM:** identical to the old reference in all 11,306 steps of the det route.
- **Pictures, old build against new, byte for byte:** 74 frames of the demo races (cache on), 74 (cache off), 74 in 16:9
  (cache on), 46 of the menus and the Normal Race. Two runs only compare when they start with the same memory card file.
- The game makes ~27,000 cache flushes per step, so `ppc_dcnote` only lists the page; the list is stamped once before the
  next FIFO bytes are handed to the GP thread. Its cost on the Vita's game thread is not measured.
- Left for the Vita: compact draws carry no indices (the primitive type and count say them); the renderer (stage 5) needs
  one shared index table per primitive type. Not covered: other tracks, story mode, 3-4 players, videos, `SR_REPLAY`.

## The game's 30 fps mode on the Vita (2026-12-27, PCH-1101) [confirmed, three runs; Auto one run]

No renderer, CPU 500 / bus 222 / GPU 222 / xbar 166, `SR_PERFTEST=1`. Game thread, ms per step (`[perftest] ... steps drew`):

| | Drawn step | Undrawn step | Both together (33.3 allowed) | Speed |
| --- | --- | --- | --- | --- |
| 1P, 30 fps mode | 49.5 | 21.3 | 70.8 | 24.6 steps/s = 41 % |
| 2P, 30 fps mode | 50.9 | 20.3 | 71.2 | 24.5 steps/s = 41 % |
| 1P / 2P, Auto | 47.5 / 50.0 | 19.7 / 19.7 | | 31.8 / 30.9 steps/s = 53 / 51 % |

- Full speed needs the game thread about 2.1x faster. An undrawn step alone is over the 16.7 ms of a step, so skipping
  more pictures cannot reach it either. The recompiled game logic is the limit, not the GP thread or the renderer.
- Partial decompilations, useful to name functions only: RidersBoulevard/sonicriderste (Tournament Edition, GPL-3.0, last
  change 2025-12) and doldecomp/sonicriders (barely started, 2022).

## Cheaper recompiled code for the game thread (2026-12-27, PCH-1101)

**Where the instructions go** (vita/tools/codecost.py: block counts from a PC run of the 1P demo race x the Vita objects; game code
only) [confirmed]: a drawn step runs 2.48 M PowerPC instructions, 5.6 ARM instructions each in the five hot files. The time is flat (top
function 7 %), so no single rewrite helps. About 855,000 loads and stores per step only ever see cached RAM and 34,000 do not; each of
them paid for the device test and the address mask.

**Test switches, all off by default** (the normal output is unchanged, checked file by file):
- `RECOMP_GQRCONST=1` + `RECOMP_RAMSITES=<list>`: constant paired-single formats; no device test or mask at the listed sites.
- `RECOMP_CRPRIV=1`: functions with calls keep scratch CR bits in locals; mfcr + rlwinm of one bit reads that bit.

| Hot-file ARM instructions per drawn step | M | per PowerPC instruction |
| --- | --- | --- |
| before | 13.78 | 5.55 |
| first cut (GQRCONST + RAMSITES) | 9.08 | 3.66 |
| second cut (+ CRPRIV) | 8.46 | 3.41 |

**Exactness** [confirmed on the PC demo route]: both cuts give the same RAM hash in 11,306 steps and 74 identical captures. The ARM-only branch of
`psq_quant` (saturating conversion, always on in 32-bit ARM builds) is not covered by that: checked by reading only.

**Speed**, 30 fps mode, no renderer, CPU 500 / bus 222 / GPU 222 / xbar 166, runs alternated; drawn / undrawn ms and share of full speed:

| | 1P | 2P |
| --- | --- | --- |
| before (runs 30, 32) | 51.3 / 21.5, 49.6 / 21.2; 40, 41 % | 49.5 / 18.9, 50.0 / 19.2; 42, 42 % |
| first cut (29, 31) [confirmed] | 38.6 / 15.7, 41.8 / 16.5; 52, 48 % | 40.6 / 14.9, 40.0 / 15.0; 50, 50 % |
| second cut (33, 35, 37) [confirmed] | 36.8 / 15.1; 54, 54, 53 % | 37.5 / 13.7; 54, 54, 54 % |
| second cut, hot files at -O3 (34, 36): no gain | 37.3 / 15.5; 53, 53 % | 37.1 / 13.6; 54, 55 % |

- 34 % fewer instructions gave about 20 % less time per drawn step. A straight line through the three versions leaves 16-18 ms of a drawn
  step that does not shrink with the instruction count [uncertain: three points, one kind of change]. Likely cause: waiting for memory; a step runs through ~400 KB
  of different code with a 32 KB instruction cache.
- **What is left:** a drawn + an undrawn step take 52 ms (1P) / 51 ms (2P), 33.3 allowed: 1.56x to go. With 16-18 ms fixed in the drawn step
  alone, fewer instructions cannot get there by themselves; what more codegen work can give is a guess, 60-65 % speed [uncertain].
  Drawing costs the game thread 22-24 ms per picture (drawn minus undrawn), the largest single target for hand-written code.
  Drawing every third step would need 50 ms for 67 (1P) / 65 (2P): 75-77 % speed at most, calculated, not tried.
- Memory-wait test at CPU 333: not done. Run 37 asked for 333 MHz and the console stayed at 500 (likely the overclock plugin's setting),
  so it counts as a third run of the second cut.
- The list of sites comes from one demo route and is game-derived (local file, never commit). A listed site that meets a device or
  uncached address is caught by the fault handler below.
- Tried without gain: `RECOMP_FLOATLOC=1` + `PPC_FLOAT_LOCALS` on top (8.80 M, more). ScePerf counters crashed the app at start; cause
  not confirmed, do not use them.

### Third cut: a safety net, no waiting on late frames, cheaper calls (2026-12-27, late night)

**Fault handler** (`fault_vita.c`, kubridge abort handler) [confirmed on the console: `SR_VITA_FAULTTEST=1`, 0 errors, 11 of 11 faults
redone, 2.9 us each]. An unchecked access to a device or to the uncached mirror faults; the handler decodes the Thumb-2 load or store, does
it through `ld32`/`st32` and goes on. The decoder agrees with the disassembler on 25,667 distinct instructions of the hot files
(`vita/tools/fault_test.py`). No real access of the demo race has needed it yet.
- It only works where nothing is mapped: a wrong access must fault. With the window at 0x90000000 the uncached mirror fell on system blocks
  at 0xD0001000-0xD0040000 and passed silently; the window is now at **0x91000000**. kubridge cannot reserve the mirror's range
  (0x80024804), so `check_unmapped` looks at start (12 ms) and every 10 s and stops the program if something appears there.

**Waiting:** the 30 fps mode waited for one more retrace after a late frame (~11 ms per drawn frame). On the Vita a late frame is
now presented at once (frame_pacing.c, as the Auto mode does).

**Cheaper code** (switches, off by default): `RECOMP_PIPE=1` (GX pipe stores inline, ~32,500 per drawn step), CTR in a local and `bctr`
tables as dense C switches (part of `RECOMP_CRPRIV`), `RECOMP_INLINE=32` (the hot files get inline copies of small leaf functions: a third
of the ~54,000 calls per drawn + undrawn step), `-DPPC_NO_ENTER` (no trace / profile / interrupt check at function entry; loops keep it).

| 30 fps mode, no renderer, CPU 500 / bus 222 / GPU 222 / xbar 166, one run each | 1P drawn / undrawn ms, speed | 2P |
| --- | --- | --- |
| second cut + fault handler, sampler on (38) | 35.5 / 14.4, 55 % | 36.7 / 13.2, 55 % |
| + pipe, CTR, no extra wait, sampler on (41) | 31.0 / 14.9, 67 % | 31.6 / 12.9, 71 % |
| + 133 functions repaired, inline, no entry cost (42) | 28.1 / 13.5, 72 % | 31.1 / 12.7, 72 % |

- PC demo route with all of it except `PPC_NO_ENTER` (Vita only: it moves when interrupts are taken): 11,306 RAM hashes and 74 captures identical.
- **Pitfall:** the other passes know only the plain `switch (c->ctr)`. Writing the dense switch first silently cost 133 functions their local
  registers; it showed as one dead stack word (8022BEAC) in 4 of 11,306 steps. `private_ctr` must run last.
- A drawn + undrawn step is 41.5 ms of work (1P) but takes 46.4 ms: the game core has no ready thread for the rest, mostly while the GP
  thread still has work queued (draw done arrives ~5 ms after the game asks) [likely].
- **That wait cannot simply be dropped** [confirmed on PC, `-DGX_DDCHECK` (ddcheck.h), 30 fps mode, both demo races]: in 667 of ~3,800
  steps after a picture the game changed memory that picture was drawn from: up to 765 vertex lines and 190 display-list lines (32 bytes
  each) in the races; the intro video changes its textures. A GP thread still reading them would draw, or parse, half-new data.
  The safe way is a faster GP thread (~24 ms per drawn frame for ~4,700 small draws), which the renderer needs anyway.

### Whole display lists as one draw (`gx_vc_list`, 2026-12-27) [output confirmed on PC; GP thread gain confirmed on the Vita, two runs each]

- Where the GP thread's time goes, run 43 (`SR_GPPROF=1`, 30 fps mode, 1P / 2P, % of its busy time): finding kept vertices 25 / 22, parsing
  20 / 18, push 10 / 11, state 8 / 7, converting 7 / 11, draw setup 7 / 7, XF registers 4 / 5, texture hash 4 / 5.
- Counted on PC in the demo races: ~96 % of the draws are in display lists, ~16 triangle strips each, one vertex format, all state (2 CP + 1 XF
  register) before the first strip. So a list is kept as one copy: vertices, then 16-bit triangle indices, one lookup, one draw command.
- PC, per frame at the end of the 1P race: ~350 lookups instead of ~4,600 (the count of run 42), ~1,700 pages checked instead of ~19,000. Price: a
  changed page converts the whole list again (~3,500 vertices per frame instead of ~1,900).
- Checked on PC with `SR_VCACHE=1`: 11,306 RAM hashes and 74 captures identical; `SR_DECODECHECK=1`: 187 M vertices, 0 mismatches. The Vita
  renderer's side (gxm_vita.c, indices from the kept block) compiles but **has not drawn yet**.

Same program, runs 44-47 alternated, 30 fps mode, no renderer, CPU 500 / bus 222 / GPU 222 / xbar 166:

| Mean of two runs (each run) | Whole lists | `SR_VCLIST=0` | |
| --- | --- | --- | --- |
| 1P GP thread, ms per drawn frame (all windows of the race) | **6.9** (6.87, 6.95) | 18.9 (18.91, 18.86) | -63 % |
| 2P GP thread | **7.3** (7.39, 7.18) | 15.9 (15.39, 16.48) | -54 % |
| 1P steps/s (60 = full speed) | 45.5 (47.12, 43.78), **76 %** | 42.2 (43.55, 40.83), 70 % | likely faster |
| 2P steps/s | 45.8 (45.08, 46.44), **76 %** | 44.2 (44.64, 43.71), 74 % | likely faster |
| 1P / 2P draw done after the game asks, ms | 1.2 / 1.1 | 2.9 / 1.6 | |

- The speed gain is about the size of the difference between two runs of the same settings (up to 3.3 steps/s), so its size is uncertain.
- A drawn + undrawn step is now 40-44 ms of game work in 33.3 allowed, and the wait is ~1 ms: what is left is the game's own code, ~1.25x.

## First picture: GXM renderer in plain colours (stage 5, 2026-12-27, PCH-1101) [confirmed in one run, 1P race]

`vita/src/gxm_vita.c`, on the render thread (core 1). Vertex or material colour times the average colour of the
draw's first texture; matrices, depth, blending and culling are the game's. The 640 x 528 picture is shown 4:3. Eleven shaders are
compiled at start with `ur0:data/libshacccg.suprx` (1.1 s); without that file the app runs on without a picture.

Demo route at 60 fps (`SR_DETCLOCK=1 SR_DETSTRICT=1 SR_FRAMERATE=0`), CPU 500 / GPU 222, means of the race windows:

| | Draws per frame | Sending (CPU) | GPU, after sending |
| --- | --- | --- | --- |
| 1P | 3,999 (up to 5,712) | **6.9 ms** (max 16.6) | 8.0 ms (max 11.6) |
| 2P | 3,109 (up to 5,518) | **5.3 ms** (max 10.9) | 7.1 ms (max 11.2) |

- The plan's gate, sending <= 15 ms, is met on the mean; the one maximum above it is in the window where the race starts.
  Only 130-380 uniform sets per frame: most draws share the state of the one before. Textures will add to both numbers.
- Compared by eye with the PC at the same frame: 3600, 3900, 4500, 4950 and 6600 (1P race): track, riders and camera in the
  same place. The split screen was drawn and timed but **not compared**: the capture list ended before it (it starts at 9013).
- **Open:** title screen, frames 8100 and 8700: holes in the panels along a slanted edge, cut at 32-pixel tiles (thin traces
  in 2100 too). Not seen in the compared race frames. Cause unknown [uncertain].
- Missing on purpose: textures, lighting, TEV, fog, draws that use a copy of the picture (1-2 per frame), exact scissor
  (whole tiles only), points.

## Textures and materials (stage 6, 2026-12-28) [confirmed on PC; first Vita run good, two-pass alpha not run there yet]

**Materials** (`gx_material.c`, shared code): a draw's state becomes two keys (fragment, vertex), shader text (Cg for the Vita, GLSL for the
PC check) and uniforms. The demo route needs 19 fragment keys, 34 pairs with the menus. Checked with `SR_GENSHADER=1`: 74 captures of both
races, at most 0.22 % of the values differ by more than 4 from the shared shader's picture (frame 4650), 0.022 % by more than 16; most
captures far less. The Cg texts pass Windows' HLSL compiler; that is a syntax check, not the Vita's compiler.

- **Constant stored alpha** (BP 0x42 bit 8): the game reads it back (the board's trail). ~60 % of the race draws blend with the source alpha
  and have a constant set, but nearly all of them do not write alpha at all (BP 0x41 bit 4), so nothing is needed there. The rest, ~17 per
  frame, take two passes on GXM (one alpha output): first the constant alone, without depth writes, then the colour. The Vita's compiler
  (libshacccg, SDK 3.0) refuses `: FRAGCOLOR` as an input semantic [confirmed]; no public source shows how to read the surface.
- **Textures:** CMPR with power-of-two sides is handed over as BC1 (`g_gx_tex_bc1`; same captures on the PC), the rest as RGBA8. All textures of the route
  together: 37 MB as RGBA8; at most ~170 alive. Power-of-two ones are stored in Morton order with y in bit 0: vitaGL's
  DXT code and Vita3K's texture hash both read that way [likely]. 48 MB pool in video memory; its peak is logged.
- **Compiled shaders** are kept in `ux0:data/sonicriders/shaders/`, the materials met in `materials.bin`; listed ones are made ready at start.
  The log says "material N was not ready" for any other: the stage's gate is none during the two demo races.
- Not drawn: copies of the picture, points, exact scissor (stage 7).
- Indirect textures: `GxFsKey.imap/icoord`, `GxFsStage.ind`, uniforms `uI`; the formulas of gx.frag, without the dynamic matrices (as there). In the
  demos only the 2P race's water has them (2 TEV stages, 2 lookups, 4 maps, from step ~10,200 of the test route). Check: `SR_VCACHE=1 SR_GENSHADER=1`.

**First Vita run** (2026-12-28, PCH-1101, CPU 500 / GPU 222, one run each; two-pass alpha not in yet):

| 30 fps mode | Speed | Drawn | Game thread per step | Sending | GPU after sending |
| --- | --- | --- | --- | --- | --- |
| 1P demo | 71 % | 21.4 fps | 22.2 ms | 5-9 ms | 17-23 ms |
| 2P demo | 77 % | 23.1 fps | 20.4 ms | 5-7 ms | 19-21 ms |

- 21 captures, compared with a PC build that also has `PPC_NO_ENTER` (it moves the interrupts, and with them the opponents' places: with
  it the PC gives the Vita's start grid): textures and colours agree, BC1 and the Morton order are right [confirmed]. Missing: the
  speed blur. PC pictures were halved from 1280 x 960, so edges always differ.
- 81 shaders at the first start: 9.4 s; kept on the card afterwards. A single one in the race: 150-475 ms.
- Textures in use: at most 5.8 MB.

**Second Vita run** (same day, with the two-pass alpha): 75 % / 22.5 fps (1P), 73 % / 21.9 fps (2P), one run. All 23 listed materials were ready;
one new one was met at the end of the 2P race (320 ms). Two causes found, **fixes not run on the Vita yet**:

- **Flicker in "Press Start"**: one of 12 menu captures had pieces of the logo missing along 32-pixel tiles. All 29 pictures of that screen lie at
  exactly the same depth (PC: 348 corners, one value) with "less or equal" and depth writes, so any rounding of the GPU's depth inside a turned
  rectangle decides [likely]. `flat_depth`: each such draw lies 2^-19 nearer than the one before. The same step on the PC: at most 91 such draws
  per frame, 63 of 74 captures identical, the others differ in a few pixels (at most 0.002 % of the bytes).
- **43 of 51 shaders were compiled again at every start** (6.6 s): the compiler pads a program to 4 bytes, `sceGxmProgramGetSize` does not
  count the padding, and the check for damaged files refused them [confirmed on the 41 files fetched].

## Building it, and keeping it apart

- `python configure.py --target vita ...` defines `VITA_PORT`: `vita/src/runtime/` takes the place of the shared files with the same name, small
  additions elsewhere stand under `#ifdef VITA_PORT`, `ppc.h` includes `ppc_vita.h`, and `gcrecomp.py --vita` writes its code to `build/gen_vita`.
- `--target host --vita-port`: the PC program with the same code (`build/host-mingw-vita`), without `PPC_NO_ENTER`, so RAM hashes can be compared.
  For PC pictures with the Vita's opponents: after `configure.py`, put `-DPPC_NO_ENTER` behind `-fwrapv` in `build.ninja`.
- `python vita/tools/check_separate.py [<author's commit>]`: without the `VITA_PORT` blocks every shared runtime file must be the author's text.
- Icon and LiveArea come from the project's fan-made icon (`setup/icon.png`, credited in README), made while building (`vita/tools/livearea.py`).
  Any .vpk holds game code: never commit or share. The Vita accepts only 8-bit palette PNGs of the exact sizes.

### Merging the author's newer `main`

- Merge into a test branch, with the real common commit as the base for the copies too: `git merge-file <ours in vita/src/runtime> <base> <theirs>`, base =
  `git merge-base`. An older author commit as base silently drops our own lines.
- New shared files compile for the Vita as they are; what they lack goes in `platform_vita.c` (`platform_restart_online`) or
  `vita/include/` (`SDL.h`: text input, for menu.cpp).
- Picture-level extras of the author (own view, wide HUD, boost and charge gauges, solo camera) work on full `GxVertex` arrays; `expand_compact`
  rebuilds them on the PC, the Vita skips these extras. The Metal City colour lift (`GX_XR_GRADE`) is not in the Vita's shaders: the game's own colours.
- Then: `check_separate.py` (set `BASE` to the merged commit), both PC builds over the demo route (RAM hashes, 74 captures; `SR_NOTIP=1`, or
  the start-up tip covers the first captures by wall clock), the generated shaders (`SR_GENSHADER=1`), the Vita build.

**Disc archives and button icons:** most files start with 0x80000001, the unpacked size (big-endian) and 24 zero bytes; then a bit stream: 0 + 8-bit
literal, or 1 + 8-bit distance + 8-bit length. Every file unpacks exactly [confirmed]. The USA disc still holds the other consoles' button
icons: the character-select sheet (`TSGME`) has PS2 cross, triangle, circle and Xbox A, Y beside the GameCube ones; the race HUD sheet
(`GTSE`) has a PS2 circle and an Xbox B. No square found; not every picture was inspected.

**Controls, for the stage that adds them:** the author's PS5 port already has the PlayStation layout (`ps5/src/input_ps5.c`, the same as `input_sdl.c`):
Cross / Circle / Square / Triangle = A / B / X / Y, R1 = Z, L2 / R2 = L / R. The Vita's L and R = L and R. Z is not used by the original game (its manual, not checked in the
code [likely]), only by extras of the author's, so it can go on Select, if the settings menu (held Back elsewhere) finds a place too. `ps5/` holds no
button pictures. The author's two button prompts (`turb_y_icon.h`, `boost_b_icon.h`) are GameCube icons from Xelu's CC0 pack (README credits), and a setting
for button icons per controller was never built (HISTORY.md). Decided 2026-12-28: the PlayStation icons will come from the same Xelu pack (check
the licence in the pack itself when it is downloaded; credit in README as the author does).

## Extra round: texture lookups (2026-12-27, PCH-1101) [confirmed, three runs each]

`SR_GPPROF=1` samples what the GP thread is doing every 1 ms (parts: gx.h `GPP_*`). 1P race, % of its busy time: finding the kept
vertices 18, parsing 14, texture hash 14, texture lookup 11, push 7, palette hash 7, draw setup 5, state 5, converting 5. Only
~260-360 of the ~4,460 draws per frame follow a state change. So (`SR_TEXKEEP=0` = as before):

- a draw with no BP write since the last one takes that draw's textures;
- with kept vertices on, a texture is sampled again only when a page of it was reported changed since. The full hash every 16th
  frame stays, so a write nobody reported is still found, as late as before.

Same build, runs alternated, `SR_PERFTEST=1`, CPU 500 / bus 222 / GPU 222 / xbar 166, no renderer:

| Mean of three runs (each run) | New | `SR_TEXKEEP=0` | Difference |
| --- | --- | --- | --- |
| 1P GP thread, ms per drawn frame (busy windows) | **22.8** (22.8, 22.4, 23.1) | 32.6 (32.0, 33.4, 32.4) | -30 % |
| 2P GP thread | **19.0** (18.4, 19.1, 19.4) | 27.7 (28.3, 27.3, 27.4) | -31 % |
| 1P game, ms per step | 33.5 (34.0, 32.1, 34.4) | 33.4 (32.3, 34.3, 33.8) | none proven |
| 2P game | 31.0 (29.5, 30.9, 32.5) | 32.2 (32.6, 32.8, 31.1) | none proven |

- The plan's gate (33 ms) is met in both races, also by the slowest single window (28.7 ms). Before stage 3: 47.9 / 37.8 ms.
- **The race itself is not faster**: ~29 of 60 steps/s, 11-12 fps in both columns. The game thread (~33 ms per step) is the limit now.
- PC: 0 mismatches in ~35 M draws and ~760,000 textures (`SR_DECODECHECK=1`; demo races, attract mode), 124 captures
  identical (74 demo races against the build before stage 3, 50 menus and race with `SR_TEXKEEP=0/1`). Not covered: videos, story mode, 3-4 players.
- Largest parts left: finding kept vertices per strip, and parsing (strips average 8 vertices).

## What the kept vertices gain on the Vita (stage 4, 2026-12-27, PCH-1101) [confirmed, three runs each]

Same build, runs alternated `SR_VCACHE=1` / `0`, `SR_PERFTEST=1`, CPU 500 / bus 222 / GPU 222 / xbar 166, no renderer.

| Mean of three runs (each run) | Kept | As before | Difference |
| --- | --- | --- | --- |
| 1P GP thread, ms per drawn frame (busy windows) | **34.6** (33.5, 35.4, 34.8) | 47.9 (47.6, 47.7, 48.3) | -28 % |
| 2P GP thread | **27.3** (27.0, 28.0, 26.9) | 37.8 (39.4, 36.8, 37.2) | -28 % |
| 1P game, ms per step | 34.1 (32.8, 34.9, 34.5) | 34.2 (33.7, 36.0, 33.0) | none proven |
| 2P game | 31.1 (31.0, 32.0, 30.2) | 33.2 (32.0, 35.0, 32.8) | none proven |

- The plan's gate is 33 ms: 1P misses it by 1.6 ms (single windows reach 42 ms), 2P meets it.
- What is left goes with the number of draws, not vertices: ~7.6 us per draw (10.6 before), ~4,460 draws per 1P frame.
  Split in the extra round above.
- Listing the ~27,000 cache flushes per step costs the game thread nothing measurable.
- "As before" is slower than the stage 2 runs (GP 46.1 / 35.1 ms, no overlap between the two sets): +4 % in 1P, +8 % in 2P. Between
  them came the FPU fix (denormals are kept) and the stage 3 code; which one costs it is not measured [uncertain].

## Second Vita: first run (2026-12-27, PCH-1101, firmware 3.65) [confirmed, one run]

Same probe (branch `vita`, no renderer), VitaSDK snapshot 2026-12-26 (GCC 15.2.0), granted clocks **CPU 444 / bus 222 /
GPU 222 / xbar 166**, no overclock. The game loads from the ISO and both demo races finish.

| | Game ms per step, mean / median / p95 | Steps/s | GP thread per drawn frame (busy race windows) |
| --- | --- | --- | --- |
| 1P | 39.1 / 34.9 / 74.5 | 22.7 | 52 ms (41-66), 37,112 vertices |
| 2P | 37.4 / 29.2 / 78.5 | 24.8 | 40 ms (26-69), 32,730 vertices |

- Near the first Vita's numbers at 500 MHz (35-39 ms and 32-38 ms mean, GP 51-65 ms). Not a like-for-like comparison:
  other clock, other compiler snapshot, one run against a +-10 % noise.
- GP windows: the `[perf]` lines of the race with over 20,000 vertices per frame (6 in 1P, 7 in 2P).

**Baseline at CPU 500 / bus 222 / GPU 222 / xbar 166 (three runs, same day; Wi-Fi Turbo plugin installed since the run
above)** [confirmed]. Game ms per step (mean) and GP thread ms per drawn frame (busy race windows):

| Run | 1P game | 2P game | 1P GP | 2P GP |
| --- | --- | --- | --- | --- |
| 1 | 35.2 | 32.6 | 46.0 | 35.2 |
| 2 | 37.1 | 31.1 | 47.5 | 34.1 |
| 3 | 34.5 | 31.9 | 44.8 | 36.1 |
| mean | **35.6** | **31.9** | **46.1** | **35.1** |

- 500 MHz is refused to a plain app (`scePowerSetArmClockFrequency` 0x802B0000): PSVshell must hold it (profile saved
  for the probe). These runs still had the FPU setting below; speed after that fix is not measured.

**RAM compared with the PC (det route)** [confirmed: 1,131 of 1,131 compared steps identical, every 10th of 11,306]. Two
things had to be fixed first:
- `SR_DETCLOCK`'s host-clock backstop fired on the slow console (step 347): use `SR_DETSTRICT=1`.
- **The Vita starts threads with FPSCR 0x03000000 (flush denormals to zero, default NaN).** The game copies integers
  through paired-single registers; a small integer is a denormal single there and came out 0 (80BBFE64: 0x429C on PC,
  0 on the Vita; also ~1e-22 residues next to the camera, 81A0611C). `fpu_ieee()` in platform_vita.c clears both bits
  in every runtime thread; after it, no step differs. A new thread on the Vita must go through `rt_thread_start`.
- Rerun: `SR_PERFTEST=1 SR_DETCLOCK=1 SR_DETSTRICT=1 SR_FRAMERATE=0 SR_RAMHASH=11500 SR_RAMHASH_EVERY=10` (~16 min on the
  Vita), then compare the `[hash]` lines with a PC log.

## What a float access costs, and where a race's time goes (2026-12-29, PCH-1101, 500 MHz) [benchmark confirmed; profile one run]

Cycles per value, everything in the cache, one 1-cycle add included:

| Access | Cycles |
|---|---|
| Load as the recompiled code does (`ldr`, `rev`, `vmov s`) | 8 |
| Load a pair through `vmov d, r, r` | 5.6 |
| Load a pair in NEON (`vldr d`, `vrev32`), used later / at once | 3.8 / 7.6 |
| Store as now | 5 |
| Store a pair through `vmov r, r, d` | 3.5 |
| Store in NEON, one value / a pair | 19 / 9 |

A drawn step of the 1P demo has ~167 thousand single loads, 40 thousand pair loads, 49 thousand single stores and 28 thousand pair stores: pairs would save ~0.5 of ~20 ms.
A drawn step runs 8.6 million ARM instructions for 2.2 million PowerPC ones; a third of them sit at branches, calls and returns.

Exact profile (run 86), share of the game's core over 10 s windows of the 1P race: 8184EDC0 5-7 %, 818BFF54 4-8 %, GX FIFO 4-5 %, 8184F404 2-4 %, 8005E77C 3 %, 8004D048 1-4 %, 8004CF6C 1-3 %,
818508A4 2 %, 800664FC 2 %. The rest is flat: the 30 first functions hold half of the time.

## Sources (read 2026-11-03)

- vita.hacks.guide, updating firmware 3.74 / HENlo: <https://vita.hacks.guide/updating-firmware-(3.74)>
- RetroHandheldHQ Vita homebrew guide (updated Oct 2026): <https://retrohandheldhq.com/posts/ps-vita-homebrew-guide/>
- consolemods: HENkaku <https://consolemods.org/wiki/Vita:HENkaku>, PSVshell
  <https://consolemods.org/wiki/Vita:Overclocking_(PSVshell)>, libshacccg
  <https://consolemods.org/wiki/Vita:Installing_Libshacccg.suprx>
- PSVshell <https://github.com/Electry/PSVshell>, PSV-Shell-Plus <https://github.com/darkelf44/PSV-Shell-Plus>;
  r/vitahacks overclock threads (2024-2026, anecdotal)
- vitaGL <https://github.com/Rinnegatamante/vitaGL>, vitaShaRK <https://github.com/Rinnegatamante/vitaShaRK>
- JK2VITA releases (raw GXM) <https://github.com/NDRWhun/JK2VITA/releases>; Client3 Vita PR
  <https://github.com/lesleyrs/Client3/pull/11>; Zenonia 3 port
  <https://github.com/MetalSyntax/zenonia3-psvita-port/releases/tag/v01.20>
- Xita <https://github.com/Xita-Project/xita> (tester build 2026-09-18); Halo CE Vita
  <https://www.gamebrew.org/wiki/Halo_CE_Vita>, Generation Amiga 2026-09-09
  <https://www.generationamiga.com/2026/09/09/halo-combat-evolved-is-being-ported-to-playstation-vita/>
- celosia <https://github.com/HenryKun55/celosia> (round 35 on 2026-10-30); repentogxm
  <https://github.com/0xl0cal/repentogxm> (v0.1.1-alpha, 2026-09-07)
- Ship of Harkinian Vita <https://psx-place.com/threads/release-ship-of-harkinian-vita.47750/>; Majora's Mask
  Vita, Time Extension 2026-04 <https://www.timeextension.com/news/2026/04/n64-classic-zelda-majoras-mask-gets-unofficial-port-for-the-ps-vita>
- AstraRecompish <https://github.com/ChatProductions/AstraRecompish>; vitarecomp
  <https://github.com/Tzeentchnet/vitarecomp>
- vitacompanion <https://github.com/devnoname120/vitacompanion>; udcd-uvc <https://github.com/xerpi/vita-udcd-uvc>,
  v1.8 with audio <https://www.gamebrew.org/wiki/UDCD_UVC_Vita_with_Audio_Streaming>; VITA2PC
  <https://gamebrew.org/wiki/VITA2PC>
