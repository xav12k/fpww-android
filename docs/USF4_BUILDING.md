# Building from source

Everything derived from the game (analysis, recompiled C, objects, the APK) is generated locally into `private/`
(git-ignored). You need your own Steam install of the game.

## PC (Linux)

Needs clang, SDL3, the Vulkan loader, libshaderc, FFmpeg (libavformat/libavcodec/libswscale/libswresample) and
Python 3 with `pefile capstone pillow numpy`.

```sh
python3 -m venv .venv && .venv/bin/pip install pefile capstone pillow numpy
sh tools/full_pipeline.sh   # function discovery, call sites, lifter, compile for x86-64 and arm64, runtime
private/build/usfiv          # run from the repository root
```

Step by step:

```sh
.venv/bin/python -I tools/funcs/discover.py && .venv/bin/python -I tools/funcs/callsites.py
.venv/bin/python -I tools/lift/lift.py && sh tools/lift/build_check.sh
.venv/bin/python -I tools/funcs/discover.py --exe cryptopp.dll --out private/analysis_cryptopp
.venv/bin/python -I tools/lift/lift.py --exe cryptopp.dll --analysis private/analysis_cryptopp --out private/lifted_cryptopp --table usf_table_cryptopp
LIFTED=private/lifted_cryptopp OBJ=private/obj_cryptopp sh tools/lift/build_check.sh
sh runtime/build.sh
```

**Renderer: DXVK native.** The game's Direct3D 9 goes to DXVK built as a native Linux library (DXVK 3.1.1, SDL3
window system), loaded at run time from `private/dxvk/libdxvk_d3d9.so` (`USF_DXVK_LIB=path` for another;
`USF_DXVK=0` falls back to the runtime's old renderer in `runtime/src/vk`). Build it once (meson, ninja, glslang):

```sh
sh tools/build_dxvk.sh             # private/deps/dxvk (v3.1.1) -> private/dxvk/libdxvk_d3d9.so
```

`USF_FPS=n` sets DXVK's frame limiter (default 60, 0 = uncapped), `USF_VSYNC=1` adds vsync. On Android the app asks
for a 60 Hz display mode and passes its rate as `USF_DISPLAY_HZ`: at the same rate as `USF_FPS` the vsync paces the
game and DXVK's limiter is off; the runtime also lets no frame through sooner than 0.9 / `USF_FPS` s after the
previous one (a loose net; `USF_FPS=0` or `USF_NOVSYNC` turn it off).

Keyboard (player 1): arrows or WASD move, U I O = light / medium / heavy punch, J K L = light / medium / heavy kick,
Enter = Start, Backspace / Esc = Back, Q / E = 3 punches / 3 kicks. Controllers work through SDL3.

## Android (arm64)

Needs the Android SDK (build-tools 35, platform 35), NDK r28c, a JDK 17 and an SDL3 3.4 Android build. No Gradle.
SDL3 is taken from `private/deps/SDL3-3.4.0` (the source tree: headers and Java) and `private/deps/sdl3-android`
(its arm64 `libSDL3.so`); `SDL3_SRC` / `SDL3_ANDROID` point elsewhere.

```sh
sh tools/android/build_dxvk_mobile.sh   # libdxvk_d3d9.so: DXVK for Vulkan 1.1 (dxvk-native 1.9.2b + mobile patches)
sh tools/android/build_native.sh   # libmain.so: runtime + recompiled game (arm64) + shaderc; libSDL3.so
sh tools/android/build_apk.sh      # private/android/usfiv-pc.apk (aapt2, javac, d8, zipalign, apksigner)
adb install -r private/android/usfiv-pc.apk
```

The home screen is the launcher in the game's look (below, "The launcher mock-up in the game's look"), drawn natively
on a Canvas like the Rayman Origins port's launcher (no WebView, no web page in the APK): `LauncherActivity` shows
`LauncherMenu` (screens, transitions, input), `MenuScreens` places everything as `docs/mockups/launcher-game.css`
does (a 1080-high stage, Hor+ on wide screens), `MenuStyle` draws the text, hints and badges, `MenuArt` holds the
game's pictures and fonts, `MenuPages` / `MenuText` the rows and texts, `LauncherHost` the actions. **No picture or
font of the game is in the APK:** after the player picks the game folder (title screen, ESCOLHER PASTA: the system's
folder picker; the folder is read where it is, with "access to all files"), the app makes the ones `MenuArt` lists
into its private `files/launcher_art/` (`ui_extract/<folder>/<name>.png`, `fonts/<name>.ttf`, the same names as the
Python tools'), once, again when the folder changes (`LauncherArt.java`: `.emz` → EMB → DXT1/3/5 → PNG;
`fonts.gfx` → DefineFont3 → TrueType; `name.usz` copies read too), and decodes them at the size the screen draws
them. Before that the title screen is drawn plain (a dark wall, the bundled OFL fonts) with the import box. The icon
is taken from `Imgs/Ícone.ico` when present; that folder
is not in git. **An APK built this way contains code recompiled from your game: never share it.**

The in-game pause is `docs/mockups/pause-game.html` drawn natively too, with the launcher's pieces (`MenuParts`,
`MenuStyle`, `MenuArt`): `PauseMenu` (screens, input, transitions) and `PauseScreens` (placement) over SDL's surface
in `GameActivity`. The MENU key of the touch pad, Android's Back and a controller's Guide open it: the last frame is
copied (`FrameShot`: `PixelCopy` at a quarter of the screen, filtered and blurred once, so the pause costs nothing per
frame) and the game thread is held with SDL's own pause (game and sound stop) — except during an online match (UDP
packets arriving at a match's rate: the other player cannot wait). Its settings are the launcher's pages that apply
in game (graphics, game, controls, online); restart-only rows are marked ↻ and get the REINICIAR badge, and
REINICIAR PARA APLICAR appears in the list. The button editor (`EditorView`) works by touch and pad (LB / RB pick,
d-pad moves, X restores, A saves, B cancels). The pause's pictures (`MenuArt.PAUSE`, ~15 MB) are decoded from
`files/launcher_art` a few seconds after the game starts.

**Online page** (Options → ONLINE, in the launcher and the pause): Online on / off, the name in lobbies (default:
the device's model; a text dialog, `TextAsk`, up to 32 letters), the other player's address (optional
`host[:port]`; empty: the LAN search) and this device's IPv4 addresses. `GameActivity` passes them as `USF_NET`,
`USF_NET_NAME`, `USF_NET_PEER` (only when set) and `USF_NET_ID` (random once per install, kept in the preferences;
the first time it takes the runtime's `<data>/net_id.txt`), and holds a Wi-Fi multicast lock while the game runs so
the LAN broadcast search reaches the phone. A PC's firewall usually drops a match hosted on the PC: host it on the
phone or tablet, or allow UDP 47610-47625 on the PC. `<data>/env.txt` is read after these and wins.

**Achievement tests** (development only; the app has no such rows since 2026-11-30): put `USF_ACH_TEST=<ids>` (the
game unlocks them itself a few seconds after boot) or `USF_ACH_RESET=1` in `<data>/env.txt`.

The art code also runs on the PC, against your Steam copy, and is compared with the Python tools' output (every
pixel, every glyph's points, advance and code):

```sh
.venv/bin/python -I tools/ui_extract.py --ui dlc/04_ae2/ui main_menu edition_mark advertise/title   # the references
.venv/bin/python -I tools/ui_extract.py --ui resource/ui option now_loading
.venv/bin/python -I tools/font_extract.py
sh tools/android/art_test.sh            # private/android/art_test/art: what the phone makes
```

## Tools

All read the game in place and write nothing into it. `private/` (gitignored) holds anything derived from the game.

| Tool | What it does |
|---|---|
| [tools/pe_info.py](tools/pe_info.py) | PE facts: sections, base, imports, exports, PDB path, wrapper check, embedded libraries |
| [tools/x86_census.py](tools/x86_census.py) | Instruction census of `.text`: x87/SSE, calls, jump tables |
| [tools/funcs/discover.py](tools/funcs/discover.py) | Function discovery: seeds, recursive descent, switch tables, "never returns", settle pass; writes `private/analysis/functions.json` |
| [tools/funcs/coverage_map.py](tools/funcs/coverage_map.py) | Picture of `.text`: code, switch tables, padding, unclaimed |
| [tools/lift/lift.py](tools/lift/lift.py) | The lifter: every function to C (`private/lifted/`), with a census of what is not handled |
| [tools/lift/build_check.sh](tools/lift/build_check.sh) | Compiles all lifted C for x86-64 and arm64 and counts errors |
| [tools/funcs/callsites.py](tools/funcs/callsites.py) | Argument bytes pushed at every indirect call site (for the runtime's objects) |
| [tools/difftest/difftest.py](tools/difftest/difftest.py) | Differential test: original x86 (native, 32-bit) vs lifted C, same inputs |
| [runtime/build.sh](runtime/build.sh) | Builds the PC executable `private/build/usfiv` (runtime + lifted code); `JOBS=n` (default 4) parallel compiles, `OUT=dir` another output folder |
| [tools/net_pair_test.sh](tools/net_pair_test.sh) | Online test: two instances play a Ranked Match over our network, headless, 58 s; shots and the sync check |
| [tools/net_sync_check.py](tools/net_sync_check.py) | Compares two instances' scene hashes from one online match (desync check) |
| [tools/play_test.sh](tools/play_test.sh) | Unattended run with a scripted pad, screenshots and a contact sheet (`private/play/`) |
| [tools/stage_sweep.sh](tools/stage_sweep.sh) | Every stage in CPU vs CPU, one run each, with screenshots (`private/sweep/`) |
| [tools/stage_gallery.py](tools/stage_gallery.py) | The stage gallery for `docs/` from a sweep |
| [tools/funcs/audit.py](tools/funcs/audit.py) | Counts places where a function is likely still missing |
| [tools/term_shot.py](tools/term_shot.py) | Terminal-style JPEG of a tool's output, for `docs/media/` |
| [tools/check_repo.py](tools/check_repo.py) | Checks the rules: files of at most 700 lines, no game content tracked |
| [tools/ui_extract.py](tools/ui_extract.py) | The game's UI pictures (`.emz`) as PNGs in `private/ui_extract/`, for the launcher mock-ups |
| [tools/font_extract.py](tools/font_extract.py) | The game's fonts as `.ttf` in `private/fonts/` |
| [tools/android/art_test.sh](tools/android/art_test.sh) | The Android launcher's art code (Java) on the PC, compared with the two tools above |


## Building and running (PC, Linux)

Needs clang, SDL3, the Vulkan loader, libshaderc, FFmpeg (libavformat/libavcodec/libswscale/libswresample), Python 3 with `pefile capstone pillow`, and the game installed
through Steam. Everything derived from the game is generated locally into `private/`.

```sh
python3 -m venv .venv && .venv/bin/pip install pefile capstone pillow
sh tools/full_pipeline.sh   # or step by step:
.venv/bin/python -I tools/funcs/discover.py && .venv/bin/python -I tools/funcs/callsites.py
.venv/bin/python -I tools/lift/lift.py && sh tools/lift/build_check.sh
.venv/bin/python -I tools/funcs/discover.py --exe cryptopp.dll --out private/analysis_cryptopp
.venv/bin/python -I tools/lift/lift.py --exe cryptopp.dll --analysis private/analysis_cryptopp --out private/lifted_cryptopp --table usf_table_cryptopp
LIFTED=private/lifted_cryptopp OBJ=private/obj_cryptopp sh tools/lift/build_check.sh
sh runtime/build.sh
private/build/usfiv          # run from the repository root
```

Keyboard (player 1, a DirectInput pad): arrows or WASD move, U I O = light / medium / heavy punch, J K L = light /
medium / heavy kick, Enter = Start, Backspace / Esc = Back, Q / E = 3 punches / 3 kicks. Game controllers work
through SDL3.

| Variable | Effect |
|---|---|
| `USF_LOG=1` | log every Windows call the game makes |
| `USF_SHOT=600,900` `USF_SHOT_DIR=dir` | write the back buffer of those frames as PPM (`tools/shots_to_jpg.py`) |
| `USF_INPUT="700-706:S;900-906:A"` | press pad buttons during frame ranges (unattended tests) |
| `USF_ALWAYS_FOCUS=1` | keep reading input when the window loses focus |
| `USF_DRAWLOG=frame` | log every draw of that frame |
| `USF_SHADER_DUMP=dir` | write the game's shaders (`tools/sm3_test.c` translates them) |
| `USF_GPU=name` | prefer the Vulkan device whose name contains this |
| `USF_NOVSYNC=1` | present without waiting for vblank (the game still paces itself at 60; use it for unattended runs) |
| `USF_ASPECT=auto` | `auto` (window shape), `16:9`, `21:9`, `32:9` or a number: ultrawide Hor+ |
| `USF_ASPECT_2D=stretch` | menus filling a wide screen (`stretch`) or at their proportions (`fit`) |
| `USF_HEADLESS=1` | no window shown and no sound (unattended tests) |
| `USF_XAUDIO2=1` | the game's sound through XAudio2 (work in progress) |
| `USF_AUDIO_DUMP=dir` | write each audio source as raw float (`tools/audio_report.py`) |
| `USF_DATA=dir` | our data folder (default `~/.local/share/usfiv-pc`: saves, settings, copies of files the game writes in its folder) |
| `USF_TEXLOG=1` | log texture creation and the DDS files the game loads |
| `USF_TEXDUMP=dir` | write every DDS the game loads to `dir` (keep it under `private/`) |
| `USF_TEXDBG=WxH` | with `USF_DRAWLOG` and `USF_SHOT_DIR`: texture 0 of that size as the game's memory and the GPU hold it |


## Runtime variables

| Variable | Effect |
|---|---|
| `USF_LOG=1` | log every Windows call the game makes |
| `USF_SHOT=600,900` `USF_SHOT_DIR=dir` | write the back buffer of those frames as PPM (`tools/shots_to_jpg.py`) |
| `USF_INPUT="700-706:S;900-906:A"` | press pad buttons during frame ranges (unattended tests) |
| `USF_ALWAYS_FOCUS=1` | keep reading input when the window loses focus |
| `USF_DRAWLOG=frame` | log every draw of that frame |
| `USF_SHADER_DUMP=dir` | write the game's shaders (`tools/sm3_test.c` translates them) |
| `USF_GPU=name` | prefer the Vulkan device whose name contains this |
| `USF_NOVSYNC=1` | present without waiting for vblank (the game still paces itself at 60; use it for unattended runs) |
| `USF_ASPECT=auto` | `auto` (window shape), `16:9`, `21:9`, `32:9` or a number: ultrawide Hor+ |
| `USF_ASPECT_2D=stretch` | menus filling a wide screen (`stretch`) or at their proportions (`fit`) |
| `USF_HEADLESS=1` | no window shown and no sound (unattended tests) |
| `USF_XAUDIO2=1` | the game's sound through XAudio2 (work in progress) |
| `USF_AUDIO_DUMP=dir` | write each audio source as raw float (`tools/audio_report.py`) |
| `USF_DATA=dir` | our data folder (default `~/.local/share/usfiv-pc`: saves, settings, copies of files the game writes in its folder) |
| `USF_TEXLOG=1` | log texture creation and the DDS files the game loads |
| `USF_TEXDUMP=dir` | write every DDS the game loads to `dir` (keep it under `private/`) |
| `USF_TEXDBG=WxH` | with `USF_DRAWLOG` and `USF_SHOT_DIR`: texture 0 of that size as the game's memory and the GPU hold it |
| `USF_EXPORT_DIR=dir` | the folder other apps (Stationz) read: `conquistas.json`, `saves.json`, `saves/`, `icones/`, `jogo.lock` (default `$XDG_DOCUMENTS_DIR/Stationz/ultra-street-fighter-iv`, Android `/storage/emulated/0/Documents/Stationz/ultra-street-fighter-iv`, else `<data>/export`) |
| `USF_EXPORT=0` | no export folder at all |
| `USF_ACH_LANG=pt-BR` | language of the achievements' names (a locale or a Steam name such as `brazilian`; default: the system locale) |
| `USF_ACH_SCHEMA=file` | read the achievements' names only from this Steam schema file (a missing file = the ids as names) |
| `USF_ACH_TEST=ACH_ID_X,ACH_ID_Y` | unlock these through the game's own unlock, `USF_ACH_TEST_MS` (default 4000) ms after the stats arrived (tests) |
| `USF_ACH_RESET=1` | start with no achievement unlocked (tests) |
| `USF_REDUCED_MOTION=1` | the toast without slide and icon pop: 200 ms fades (the system's "reduce motion") |
| `USF_ACH_TOAST=runtime` | Android: the runtime draws the toast into the game's frame as on the PC (default: the app's `AchToastView` draws it at the screen's resolution and the runtime touches nothing) |
| `USF_FONT_DIR=dir` | where the toast's `Poppins-Regular.ttf` / `Poppins-SemiBold.ttf` are (default: `fonts/` beside the binary, the repository's `runtime/assets/fonts/`, the APK's `assets/fonts/`) |
| `USF_SHOT=toast+24` | captures counted in frames from the first toast drawn (the runtime event `toast`) |
| `USF_INPUT_CMD=file` | a remote control for tests: each line added to the file presses those `USF_INPUT` letters (`A`, `D`, `S`...) for 6 frames; `SHOT` captures the next frame into `USF_SHOT_DIR` (on Android: a file in the data folder, written with `adb shell`) |
| `USF_NET=1` | online play over our own network (also on when `USF_NET_ID` or `USF_NET_PEER` is set); off (default): lobbies and P2P answer nothing, as before |
| `USF_NET_ID=n` | this player's id (the CSteamID's account number; default: a random one kept in `<data>/net_id.txt`) |
| `USF_NET_NAME=name` | this player's name in lobbies (default `Player <id>`) |
| `USF_NET_PORT=n` | our UDP port (default: the first free one of 47610..47625) |
| `USF_NET_PEER=host[:port],...` | where else to look for lobbies (another machine, a forwarded port, a VPN address); searches also go to the local ports and, unless `USF_NET_LAN=0`, to the LAN broadcast |
| `USF_NET_LOG=1` | log lobby and session calls (`2`: and every P2P packet in hex); the per-channel packets/s line is always on during a match |
| `USF_LOG_CALLS=text` | log only the Windows / Steam calls whose name contains `text` (e.g. `ISteamMatchmaking`) |
| `USF_INPUT="joined+90-96:A;1000-1600/40:S"` | scripted pad ranges may repeat (`/40`) and count from a runtime event: `lobby`, `joined`, `entered`, `battle` |
| `USF_TIMESCALE=2` `USF_TIMESCALE_UNTIL=event` | tests: the game's clocks run that much faster until the event (menus reached sooner), then normally |
| `USF_SCENE_HASH=battle+0-1500` | log a hash of the screen's middle band for those frames (`tools/net_sync_check.py`); `USF_SHOT` also takes `battle+600` |

### Online play (our own network, between copies of this port)

Each player runs the port from their own Steam install; nothing talks to Steam. On one machine or a LAN:

```sh
USF_NET=1 USF_NET_NAME=Ana private/build/usfiv           # PC 1: Multiplayer Battle -> Ranked Match -> Create Match
USF_NET_NAME=Bia USF_NET_PEER=192.168.0.10 private/build/usfiv   # PC 2: ... -> Quick Match (USF_NET_PEER optional on a LAN)
```

The game asks for its benchmark (main menu, Benchmark) once before multiplayer. Two instances on one PC need their
own data folders (`USF_DATA`). Over the Internet only with a forwarded UDP port or a VPN. Details and limits:
[studies/online-play-2811.md](studies/online-play-2811.md).

### Achievements and the export for other apps

The game's achievements are kept in `<data>/achievements/state.json` and shown as a toast at the top centre when
one unlocks (PC: the runtime, 1.3 x the guide's measure; Android: the app, at the screen's resolution), in the look of the Station-Z visual guide (up to 3 stacked, then "+N", the 100% one in gold). Names,
descriptions and icons come from the user's own Steam: the schema
`~/.local/share/Steam/appcache/stats/UserGameStatsSchema_45760.bin` is read in place; for the icons (and for
Android, which has no Steam), make the achievement pack once:

```sh
.venv/bin/python -I tools/achievements_pack.py                       # -> ~/.local/share/usfiv-pc/achievements/
.venv/bin/python -I tools/achievements_pack.py --zip ~/usfiv-achievements-pack.zip   # also one zip for the phone
```

The toast's font is Poppins (SIL OFL, `runtime/assets/fonts/` with its `OFL.txt`; the APK carries it as
`assets/fonts/`). Nothing of the pack goes into git. The export's format:
[studies/achievements-saves-android-export.md](studies/achievements-saves-android-export.md), sections 3 and 4.

### The launcher mock-up in the game's look

[mockups/launcher-game.html](mockups/launcher-game.html) is the launcher drawn with the game's own pictures and fonts:
the title screen (import the game's folder, then press start), the main menu (Play, Settings, Achievements,
Statistics, Game files, About, Quit) and the options screen with the Android launcher's settings, with the game's
transitions. The pictures come from your own Steam copy into `private/` (never into git):

```sh
.venv/bin/python -I tools/ui_extract.py --ui dlc/04_ae2/ui main_menu edition_mark advertise/title
.venv/bin/python -I tools/ui_extract.py --ui resource/ui option now_loading
.venv/bin/python -I tools/font_extract.py
xdg-open docs/mockups/launcher-game.html          # Chrome / Chromium / Firefox, opened from the repository
```

Arrows / WASD move, Enter confirms, Esc goes back, Q / E change page, X restores defaults; a gamepad and the
mouse work too. `?lang=en` shows it in English, `?demo=1` walks through the screens by itself. Without the
pictures it still works, on a plain background, and says which tool to run.

[mockups/pause-game.html](mockups/pause-game.html) is the in-game pause in the same look, over a fight with the
touch controls: the pause list (continue, settings, controls, button positions, restart to apply, home screen,
quit game), the in-game settings (graphics, game, controls; restart-only rows are marked ↻ and get a RESTART badge
when changed) and the button positions editor. Its fight frame is a 1080p shot of the PC build kept as
`private/ref/fight_1080.png` (any `USF_SHOT` frame of a fight, converted with `tools/shots_to_jpg.py`); without it
the fight is a plain background. Esc / P / Start open and close the pause; a gamepad works through the browser's
Gamepad API (A, B, X, LB / RB, Start, d-pad and stick with repeat). `?screen=game|pause|opts|page:ctl|edit`,
`?mode=arcade|versus|training|trial` (the brush word over the list), `?wall=full`, `?changed=1`, `?lang=en`,
`?screen=page:net` (the ONLINE page; its text rows use the browser's prompt where the app shows its dialog).
