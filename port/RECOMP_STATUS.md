# Watch_Dogs Android — Port Status & Verification Ledger

Target build: **Watch_Dogs** (PC Win64, Disrupt Engine, DirectX 11, `v1.06.329`, `bin/watch_dogs.exe` + `bin/Disrupt_b64.dll` + `bink2w64.dll` + `systemdetection64.dll` + `GFSDK_SSAO.win64.dll` + `GFSDK_TXAA.win64.dll` + `data_win64/` ~14 GB).

## Architecture
- **CPU**: Clean-room on-device x86-64 → ARM64/x86-64 Cranelift Lazy JIT (`jit/`, `wdjit-v1`), `iced-x86` decoder + Cranelift `0.138` backend, live `XMM0–XMM15` NEON register allocation, inline `LOCK`/atomic RMW/CAS, fused `CMP`/`TEST` branches, ARM64 x86-TSO acquire/release ordering, Win64 SEH (`eh64.c`) + architectural `POPFQ` Trap Flag (`TF=0x100`) single-step handling + `__C_specific_handler`, relocatable 32-byte synthetic PE stubs with lexicographically sorted Export Directory, and persistent disk code cache (`wdjit-v1-aarch64-*.bin`, ~313 MB after full world load).
- **Graphics**: Direct3D 11 + DXGI + clean-room DXBC SM5.0 shader reflection (`runtime/src/d3d_reflect.c`: `D3DReflect`, `ID3D11ShaderReflection`, `ConstantBuffer`, `Variable`, `Type`, `RD11` header stride offsets, HLSL basic type fallback) → DXVK-Native `1.9.2b` (`gfx/dxvk/`, `gfx/hp_d3d11.cpp`) → Vulkan (`robustBufferAccess`/`robustness2` enabled via `HP_DXVK_NO_ROBUST=0`, full render-pass barriers & store ops via `HP_DXVK_RP_OPT=0`/`HP_DXVK_TBDR_OPT=0`/`HP_DXVK_NO_INVPOS=0`, `d3d11.floatControls = False`, `d3d11.relaxedBarriers = False`, `d3d11.disableMsaa = True`, precision `30/60 FPS` frame pacer, mobile DXGI adapter identity normalization to `AMD Radeon HD 7970` / `1002:6798` for `systemdetection64.dll`, and `libadrenotools` Auto/Turnip/System/Custom `.zip`/`.so` Vulkan driver loader).
- **Audio**: XAudio2 2.7 (`runtime/src/xaudio2.c`, packed 1068-byte `IXAudio2::GetDeviceDetails` for `bink2w64.dll`) → SDL3 low-latency stereo float stream (`AAudio` on Android, 48 kHz).
- **Input**: XInput 1.3 (`runtime/src/xinput.c`) + Win32 Raw Input + `PadView.java` touch gamepad with dedicated right analog stick, D-pad, face buttons, `Map`/`Start`/`Pad X` toggle, and automatic hide on physical gamepad input.
- **Win64 & Offline Ubisoft Connect (`runtime/src/zz_wd_compat.c`, `ue5_compat.c`, `uplay_r1.c`)**:
  - MSVC 2010 `MSVCP100.dll` `+8`-byte `_Mylock` `basic_streambuf` ABI layout + full `MSVCR100.dll` case-insensitive string/wide-string compare (`_stricmp`, `_strnicmp`, `_wcsicmp`, `_wcsnicmp`, `_stricmp_l`, etc.), conversion, and formatting suite.
  - Clean-room PE Authenticode DER PKCS#7 signer CN parser (`CryptQueryObject`/`CryptMsgGetParam`/`CertFindCertificateInStore`/`CertGetNameStringW`).
  - Offline `uplay_r1_loader64.dll` with ABI-exact `void**` `UPLAY_SAVE_Read`/`UPLAY_SAVE_Write` and 32-bit `UPLAY_SAVE_Handle`, storing accessible Disrupt `FCbn` saves in `Android/media/com.fpww.volvisionmods/saves/`.

## Verification Ledger

### Host-Verified (Linux x86-64, Xvfb 800×600, Mesa Lavapipe)
| Milestone | Status | Evidence |
|---|---|---|
| Linux x86-64 Lazy JIT host build (`build/host-lazy/wd-lazy`) | PASS | Clean compile & link (`19 MB` binary) |
| Runtime PE unpack + 6-module relocation + `D3DReflect` SM5.0 binding | PASS | Clean Ubisoft boot logo rendered (`srvs=4`, all CBs/SRVs bound) |

### Android ARM64 Hardware Verification (Samsung Galaxy Tab S8 Ultra · `SM-X900` · Snapdragon 8 Gen 1 · Adreno 730 · 8 GB RAM · Android 16 · `v0.1.0-lazy` code 7)
| Milestone | Status | Evidence |
|---|---|---|
| Clean-room ARM64 APK build (`0` lifted symbols, 16-KiB `0x4000` PT_LOAD, `zipalign -P 16 4`, v2+v3 signed, no v4 `.idsig`) | PASS | `out/WatchDogs-Android-Lazy-0.1.0.apk` (`8.1 MB`, `versionCode 7`, SHA-256 `7797baefc41cfe1e711b85edce7dd1faa89d0b26e533fef62821dd8c2cc62946`) |
| Clean-tree repository audit (`0` game files/binaries/private IPs) | PASS | `python3 tools/audit_clean_tree.py` (`AUDIT PASS`) |
| Bilingual Launcher (German auto-detect, SD card 14 GB game detection, presets, resolution/FPS, Vulkan driver Auto/Turnip/System/Custom, Clear JIT Cache, Copy/Export Log) | PASS | `docs/shot_launcher.jpg` |
| Stock `Auto` Vulkan driver selection (`System (auto, gpu='Adreno730v2')`) | PASS | Verified on clean stock relaunch (`debug.wdrecomp.env` cleared); avoids bundled Mesa Turnip 25.99.99 `VK_ERROR_DEVICE_LOST` on Disrupt SM5.0 compute shader `#4400..#4600` |
| Warm boot → Ubisoft Logo → `Press Any Key` → 3D Main Menu (`v1.06.329`) | PASS | `~12–24 s` warm boot (`wdjit-v1` `313.4 MB`), `30.0 fps` locked, `docs/shot_menu.jpg` |
| `New Game` → 4,600+ SM5.0 shaders reflected → Opening Merlaut/Damien cinematics → **Real-Time 3D May Stadium Gameplay (`Shoot Maurice.`)** | PASS | `17.3–21.6 fps` in 3D May Stadium at `720p` (`1280×800`), `~4.99 GB` PSS (`3.10 GB` RSS), `docs/shot_scene_3d.jpg`, `docs/shot_gameplay.jpg` |
| Live Touch Controls (Left Stick movement, Right Stick camera look, Face Buttons, D-Pad) | PASS | Verified walking Aiden forward & rotating camera in May Stadium; D-Pad + `A` navigation in Main Menu |
| Audio (`XAudio2` → SDL3 AAudio 48 kHz 2ch float) | PASS | `48.0 kHz`, `0 underruns` steady-state across menus, cinematics, and 3D gameplay |
| Save Persistence & Cold-Restart `Continue` (`Android/media/com.fpww.volvisionmods/saves/`) | PASS | Real Disrupt `FCbn` (`nbCF`) saves (`1.save` 1.6 KB, `2.save` 17.5 KB) written and cleanly reloaded on `Continue` with zero heap errors |
| Clean Exit (`Quit to Desktop`) & Immediate Relaunch without Force-Stop | PASS | Verified `:game` terminates cleanly (`CLEANLY_EXITED`) and relaunches cleanly (`PID 28999`) |
| Adreno 6xx, Adreno 7xx/8xx (Vulkan 1.3+), Mali / Immortalis / Xclipse | PENDING | Auto-Turnip (Adreno 6xx) & System (7xx/8xx/Mali) paths implemented; physical testing on additional SoCs pending |

### Known Limitations (`v0.1.0`)
- **Adreno 730 legacy Vulkan 1.1 (`v512.530` on Tab S8 Ultra):** Minor reflective tile artifacts can appear on glossy floor areas under Samsung's stock Vulkan 1.1 driver; bundled Mesa Turnip 25.99.99 currently hits `VK_ERROR_DEVICE_LOST` on Disrupt's first open-world compute pass (`#4400..#4600`) on Adreno 730. Users on Adreno 7xx can test newer custom Turnip releases via **Import Vulkan Driver (.zip / .so)** in the Launcher.
- **First-Run Compilation Time:** First boot compiles x86-64 functions to ARM64 on-device (~1–3 min) and first New Game load compiles world simulation functions (~2–3 min); subsequent boots and loads reuse the persistent `wdjit-v1` disk cache (~12–24 s).
