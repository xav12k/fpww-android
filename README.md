# Fire Pro Wrestling World - Android (static recompilation)

Android port of the Steam (Windows, x86-32, Unity 5.6.5 / Mono) build of Fire Pro Wrestling World, made by Shadow Xavier.

Method: the "USF4 method" - the game's x86 code is lifted ahead of time to C and compiled for ARM64, with our own
Windows runtime and Direct3D 9 on Vulkan (DXVK). No emulation, no Wine.

This repository starts from the code of **UltraStreetFighterIVPCRecomp by BelmanteGu**
(https://github.com/BelmanteGu/UltraStreetFighterIVPCRecomp), used with the author's permission.

No game files are in this repository. You need your own copy of the game.

## Status
- Phase 1 (analysis of FireProWrestlingW.exe and mono.dll): done, see docs/FPWW_ANALYSIS.md
- Next: lifter front end for this exe, then runtime, Mono handling, launcher and test.
