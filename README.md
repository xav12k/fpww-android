# FPW for Android (unofficial)

An unofficial Android port of the Steam version of Fire Pro Wrestling World (Windows, 32-bit, Unity 5.6), made by Shadow Xavier.
**You need your own copy of the game.** Nothing of the game is in this repository or in its APKs: no code, no pictures, no sound.

## Play
1. Install the newest APK from [Releases](https://github.com/xav12k/fpww-android/releases).
2. Copy your game folder from the PC to the phone (the one with `FireProWrestlingW.exe` and `FireProWrestlingW_Data`), for example into `Download`.
3. Open the app: it finds the folder, or choose it under FILES. Press PLAY.

**DLC:** on your PC, Steam keeps a list of what you have installed: `steamapps/appmanifest_564230.acf`. Copy it to the
phone and pick it under FILES, ADD DLC (or put it into the game folder). The app switches on the DLC packs in that list (see them under FILES). A few small packs have no download of their
own on Steam (Entrance Craft, Move Craft, Parts Craft, the Takayama charity packs), so they may be missing from it.

New versions show up in the app by themselves, with what is new in them.

## What you need
- Android 10 or newer, a 64-bit phone with Vulkan 1.1, about 4 GB of memory or more
- Snapdragon (Adreno), and other chips: Mali, Exynos (little tested: please send your log)

## How it works
The app translates the game's x86 code to ARM64 while it runs (`runtime/src/jit_arm64.c`), answers the Windows calls itself
(`runtime/src/hle_*.c`) and draws Direct3D 9 through DXVK on Vulkan (`gfx/`). No Wine and no other emulator.

## Thanks
This port starts from **UltraStreetFighterIVPCRecomp by BelmanteGu**
(https://github.com/BelmanteGu/UltraStreetFighterIVPCRecomp), used with the author's permission. DXVK (zlib), SDL3 (zlib),
libadrenotools (BSD-2-Clause), etcpak (BSD-3-Clause).

Fire Pro Wrestling is a trademark of its owner, Spike Chunsoft. This project is not made, checked or supported by them.
