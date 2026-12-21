# Action Arcade Wrestling - Android (Lazy JIT)

Work in progress open-source port of the PC game (Unreal Engine 4, Win64, D3D11) using the
watch-dogs-android method: on-device x86-64 to ARM64 JIT, a Win64 runtime written in C,
DXVK-Native (D3D11 to Vulkan) and SDL3.

- Made by Shadow Xavier. See NOTICE and LICENSE (MIT, from the original project).
- The APK contains no game files. Import your own legal copy in the launcher.
- Build: GitHub Actions workflow "Build Lazy JIT APK" (or `./build.sh --lazy`).
- Status: early. First boot translates code on the device and takes minutes.
