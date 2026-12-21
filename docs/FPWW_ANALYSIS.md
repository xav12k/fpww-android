# FireProWrestlingW.exe / mono.dll analysis (v2.08.4, Steam)

- FireProWrestlingW.exe: PE32 (x86), image base 0x400000, relocations present, entry RVA 0x88e677 (inside .text, so the
  Steam wrapper is already removed; an empty-ish .bind section remains), Unity 5.6.5p3 player linked into the exe.
- .text is about 14.9 MB; roughly 42,000 functions (push-ebp prologues 41,465; int3-padded starts 42,161).
- Imports: kernel32, user32, gdi32, advapi32, ws2_32, winmm, hid, opengl32, winhttp, dnsapi, iphlpapi, ole32, oleaut32,
  imm32, shell32, shlwapi, version. D3D9 / D3D11 are loaded at run time. The exe accepts -d3d9 (use it: reuses the D3D9 layer).
- Mono is loaded at run time: FireProWrestlingW_Data/Mono/mono.dll (PE32, 2.1 MB, ~4,400 functions), 212 mono_* functions
  are resolved with GetProcAddress. The build contains the AOT compiler and a full-aot / aot-only mode. No interpreter.
- Plugins: steam_api.dll, CSteamworks.dll (Steamworks.NET wrapper), codex.dll, GameOverlayRenderer.dll, steamclient.dll (stub/offline).
- Main risk: Mono compiles the C# game code to x86 at run time. A static recompiler cannot see that code. Plan: AOT-compile
  all managed assemblies in full-aot mode first, lift the result, and keep only mono's small runtime stubs dynamic.
