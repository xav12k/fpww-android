# Project: watch-dogs-android

Clean-room Android ARM64 port (Dual-Mode: on-device Cranelift Lazy JIT + Self-Build AOT) of **Watch_Dogs** (PC Win64, Disrupt Engine, DirectX 11).

- **Architecture**: Win64 `bin/watch_dogs.exe` + `bin/Disrupt_b64.dll` + companion DLLs (`bink2w64.dll`, `GFSDK_SSAO.win64.dll`, `GFSDK_TXAA.win64.dll`, `systemdetection64.dll`) -> Cranelift ARM64/x86-64 JIT (`jit/`, persistent cache `wdjit-v1`) -> own Win64/CRT/Uplay-R1/XAudio2/DXBC/Authenticode runtime (`runtime/`) -> DXVK Native 1.9.2b D3D11 -> Vulkan -> Android SDL3 (`com.fpww.volvisionmods`).
- **No Wine, Box64, or emulator.**

## Source & Legal Boundary
- Bring your own legally owned PC copy of Watch_Dogs (Win64 DirectX 11: `bin/watch_dogs.exe`, `bin/Disrupt_b64.dll`, `data_win64/`).
- Never commit game files, `.exe`, `.dll`, `.dat`, `.fat`, `.bik`, `.so`, `.a`, `.apk`, keystores, or private LAN IPs.
- Run `python3 tools/audit_clean_tree.py` before committing or releasing.

## Layout
- `jit/`: Clean-room Rust Cranelift x86-64 -> ARM64/x86-64 JIT (`wdjit-v1`), including architectural `POPFQ` Trap Flag single-step SEH support and dead-branch SIMD/MMX decode guards.
- `runtime/src/`: Portable Win64 runtime (`core.c`, `k32_*.c`, `user32.c`, `ucrt.c`, `ue5_compat.c`, `xaudio2.c`, `wasapi.c`, `uplay_r1.c`, `zz_wd_compat.c`, `w64_jit.c`, `native_call.c`), `runtime/include/eh64.{h,c}` (`__C_specific_handler` SEH scope-table dispatch).
- `gfx/`: DXVK Native 1.9.2b D3D11 + Android WSI (`gfx/dxvk/`) and guest COM bridge (`gfx/hp_d3d11.cpp`).
- `android/`: Android app (`com.fpww.volvisionmods`), EN+DE launcher (`Launcher.java`, `GameImporter.java`, `VulkanDriverManager.java`, `PadView.java`, `WdActivity.java`), native entry (`android_main.c`, `vk_driver.cpp`, `CMakeLists.txt`).
- `host/`: Linux x86-64 debug host (`tools/build_host_lazy.sh` -> `build/host-lazy/wd-lazy`).
- `tools/`: `build.sh` (Dual-Mode `--lazy` / `--aot`), `build_android_so.sh`, `build_dxvk.sh`, `fetch_deps.sh`, `make_icon.py`, `audit_clean_tree.py`.

## Build
- Clean-Room Lazy JIT APK (Docker): `./build.sh --lazy` -> `out/WatchDogs-Android-Lazy-<ver>.apk`
- Self-Build ARM64 AOT APK (Docker): `./build.sh --aot "/path/to/Watch_Dogs"` -> `out/WatchDogs-Android-AOT-<ver>.apk`
- Linux x86-64 host: `sh tools/build_host_lazy.sh` -> `./build/host-lazy/wd-lazy /path/to/Watch_Dogs /path/to/userdir`
