# Plan

**Order:** first playable on the PC (Linux x86-64, native Vulkan, our own recompiled code and runtime: no Wine or
Proton), then the same code built for Android arm64.

**Goal:** Ultra Street Fighter IV, the Steam (Windows) build, running **natively on Android arm64**: the game's x86
code recompiled ahead of time to arm64, no CPU emulation and no runtime translation (no FEX, box64, Wine or Proton in
the result). Adreno first, but every Vulkan 1.1 phone GPU is a target (Mali, PowerVR, Xclipse): no feature that only
some drivers have is required.

## Architecture

```
 SSFIV.exe (x86-32, read in place)          our code
 ─────────────────────────────────          ─────────────────────────────────────────────────
 .text  ──(lifter, ahead of time)──▶  C per function ──▶ clang ──▶ x86-64 (PC) and arm64 (Android)
 .rdata/.data ──(mapped at runtime)──▶  guest memory at 0x00400000..  (32-bit pointers stay valid)
 imports (425 Windows functions) ────▶  runtime: our own KERNEL32 / USER32 / WS2_32 / ... answers
 d3d9 / d3dx9 ───────────────────────▶  D3D9 layer on Vulkan 1.1 (SM3 shaders -> SPIR-V ahead of time)
 DSOUND / DINPUT8 / XInput ──────────▶  SDL3 audio and input (Android: on-screen controls + gamepads)
 steam_api / curllib / cryptopp ─────▶  stubs first (offline); online is a later, separate question
```

Why this shape:

- **Fixed image base, relocations stripped** (`0x00400000`): the data sections must sit at their original addresses,
  so the arm64 process reserves the low 4 GB window and the game's heap is kept inside it. Every pointer the game
  stores is 32-bit.
- **Same source as the Xbox 360 build.** The Xbox 360 port already maps the D3D calls, the archive formats, Scaleform
  and CRI audio. Those maps name functions here, and its Vulkan renderer and Android app are the base for ours.
- **The CastlevaniaPCRecomp lifter** (x86-64 -> LLVM IR, verified function-by-function on a Galaxy S23) is the starting
  point for the x86-32 lifter.

## Milestones

| # | Milestone | Done when |
|---|---|---|
| M1 | **Analysis**: PE facts, instruction census, what the game needs from the system | study with the numbers and screenshots |
| M2 | **Function discovery**: every function start, switch tables, vtables, C++ exception data | a function list that the lifter accepts, coverage measured |
| M3 | **Names from the Xbox 360 build**: match functions by strings, constants and call shape | the D3D, file, Scaleform and main-loop functions named |
| M4 | **x86-32 lifter**: functions to LLVM IR / C, x87 and SSE exact | sampled functions match the original on PC and on arm64 |
| M5 | **Runtime**: guest memory, PE mapping, Windows calls, threads, files | the game boots to its frame loop under our runtime on PC |
| M6 | **Graphics**: D3D9 on Vulkan 1.1, SM3 shaders to SPIR-V | title screen and a fight drawn on PC |
| M7 | **Audio and input** through SDL3 | a fight played with sound |
| M8 | **Android**: APK, launcher, touch controls, Adreno and Mali checked | a fight on a phone at 60 fps |

## Known risks

- **x87 math.** About 44,000 x87 instructions (M1). Most are float returns through `st(0)`, but bit-exact results matter
  for replays and netplay. To be measured per pattern in M4.
- **Indirect control flow.** 31,917 indirect calls (C++ virtual calls) and 652 jump-table jumps: every target must be
  known ahead of time or reach a lookup table at run time.
- **C++ exceptions and SEH** (MSVC 2010, x86 frame-based SEH): not measured yet.
- **Mali/PowerVR drivers.** The renderer must stay inside Vulkan 1.1 core plus optional features.
