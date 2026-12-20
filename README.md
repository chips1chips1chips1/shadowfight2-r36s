# Shadow Fight 2 for the R36S

Shadow Fight 2 running on the R36S (dArkOS / ArkOS, 32-bit ARM game code on a 64-bit system, SDL2 + KMSDRM + GLES2).

> **Built on [franciscoclou/shadowfight2-vita](https://github.com/franciscoclou/shadowfight2-vita).**
> This is an R36S adaptation of that project. The hard part (a Marmalade `s3e` runtime that runs the game's original
> ARM code, plus the patches that make it behave) is franciscoclou's work, and this port only exists because of it.
> If you own a PS Vita, go to the **[releases page](https://github.com/franciscoclou/shadowfight2-vita/releases)**
> for the real thing, and please star the repo.

Like the Vita port, this repository contains **no game code or data**. The builder takes **your own** Shadow Fight 2
APK, unpacks it, and downloads the content packs from Nekki's own servers.

## What you need

**The game**
- Your own Shadow Fight 2 **1.9.38** APK (the `armeabi-v7a` build). The builder checks the version and refuses others.

**On your PC (to build)**
- Windows 10 (2004 or newer) or Windows 11 with WSL, **or** any Debian/Ubuntu machine (Ubuntu 22.04+ recommended).
- An internet connection: about 300 MB of content packs plus the SDL2 and zlib sources.
- Free disk space for the build folder (`~/sf2`): the packs alone are about 300 MB, and the unpacked game data and toolchain output add more.

**Build dependencies** (installed for you; listed in case you do it by hand)

| What | Why |
|---|---|
| `build-essential`, `make`, `cmake`, `pkg-config` | build system |
| `gcc-arm-linux-gnueabihf`, `libc6-dev-armhf-cross` | 32-bit ARM cross compiler and C library |
| `libdrm-dev`, `libgbm-dev`, `libasound2-dev` | headers SDL2 needs for the KMSDRM video and ALSA audio backends |
| `curl`, `ca-certificates`, `unzip`, `zip` | downloads and archives |
| `python3` | unpacks the APK and fetches the content packs (`tools/make_game_data.py`) |

Downloaded and cross-compiled automatically: **zlib 1.3.1** and **SDL2 2.30.9** (override with `ZLIB_VER` / `SDL_VER`).
Optional: Python **Pillow**, only if you want to change the cursor picture (see below).

**On the R36S**
- dArkOS or ArkOS with a PortMaster-style `ports` folder.
- 32-bit ARM support: the loader `ld-linux-armhf.so.3` and 32-bit versions of the Mali libraries (`libEGL`, `libGLESv2`,
  `libgbm`, `libdrm`) and ALSA. The launcher looks in the usual places, writes what it found to `log.txt`, and shows a
  message on screen if something is missing. A fallback SDL2 is bundled in `libs.armhf`.

## Build it

### Windows

1. Unzip this repository (keep all of it together) and double-click **`ShadowFight2-MakePort.bat`**.
2. If Ubuntu for WSL isn't installed it installs it. Windows may ask for a restart; restart and run the file again.
3. Pick your APK, then pick where to put the result. A `Shadow Fight 2 Port` folder is created there.
4. Leave the window open. The first run downloads the packs and compiles SDL2, which takes a while; later runs skip
   anything already done.

The window shows one line per step (`[1/6] Build tools` ... `[6/6] Assemble the port folder`) and one line per source
file while compiling. Compiler warnings and tool output are kept out of the way; if a step fails, the last lines are
shown and the full log is saved to your Desktop as `ShadowFight2-MakePort-error.log`. A copy of the log
(`build-log.txt`, plain UTF-8) is also placed in the output folder.

### Linux / WSL

```bash
sudo apt-get install -y build-essential cmake make pkg-config curl ca-certificates unzip zip python3 \
    gcc-arm-linux-gnueabihf libc6-dev-armhf-cross libdrm-dev libgbm-dev libasound2-dev
bash tools/r36s/make-port.sh /path/to/shadowfight2.apk
```

The result is in `~/sf2/ShadowFight2_port_ready`. Optional environment variables: `SF_APK`, `SF_BASE` (work folder,
default `~/sf2`), `SF_OUT` (output folder), `SDL_VER`, `ZLIB_VER`. The script is safe to re-run: it skips finished steps.
Detailed logs go to `~/sf2/work/*.log` (`build.log` has the compiler output).

## Install on the R36S

Copy the **contents** of the finished folder into the `ports` folder of your SD card (`Shadow Fight 2.sh` and the
`shadowfight2` folder), restart EmulationStation, and launch **Shadow Fight 2** from Ports.

## Controls

The screen is 4:3 (640x480), the game's native shape. No touch controls are drawn; the pad presses them for you.
These are the defaults; every button can be changed in `settings.txt` (see below).

| In a fight | |
|---|---|
| Stick / D-pad | move |
| A (right) | punch |
| B (bottom) | kick |
| Y (left) | ranged weapon |
| X (top) | magic |
| L1 or L2 | dash left |
| R1 or R2 | dash right |
| START | pause |

**Menu cursor.** SELECT toggles it. Left stick or D-pad moves it, right stick nudges it, **R2** slows it, **L2** speeds
it up, and the bottom face button (B) is your finger (hold it to drag or scroll). By default the cursor hides when a
fight starts, shows when it ends, and START in a fight shows it for the pause menu.

## Settings and custom controls

`ports/shadowfight2/settings.txt` sits in the port folder, next to `data/`. It is written the first time the game
runs; it is never shipped, so copying a newer build over an old one will not overwrite your edits. Change a value,
save it, start the game again. Delete the file to get the defaults back.

**Controls** are one line per action, `action = BUTTON`. Put several buttons on one line, separated by commas, and any
one of them does the action; `NONE` turns an action off. Names are not case sensitive, and `dash left` and `dash_left`
are the same.

```
punch = A
kick = B
ranged = Y
magic = X
dash_left = L1, L2
dash_right = R1, R2
pause = START
cursor_toggle = SELECT
cursor_click = B
cursor_slow = R2
cursor_fast = L2
```

Buttons: `A B X Y` as printed on the R36S (A right, B bottom, X top, Y left; `SOUTH EAST WEST NORTH` name them by
position instead), `L1 R1 L2 R2`, `START SELECT`,
`UP DOWN LEFT RIGHT`. Walking is always the left stick and the D-pad. A mistake is not fatal: an unknown button is
skipped, and an action left with no valid button keeps its default (the details go to `data/debug.log`). Quitting is
done by the launcher (Hotkey + Start). The picture on the in-game CONTROLS screen shows the defaults.

**Other settings**

| Setting | Default | |
|---|---|---|
| `cursor_speed` | `760` | cursor speed in pixels per second at full stick (scaled to the screen width) |
| `cursor_auto` | `1` | hide the cursor in fights, show it elsewhere |
| `cursor_start` | `1` | cursor on at launch |
| `stick_deadzone` | `40` | how far the stick must move before the fighter walks (0-127) |
| `screen_size` | `640x480` | for other panels, use their native size |
| `cheats` | `1` | unlimited energy, plus a shop button to a panel with coins, gems and a progress reset; `0` turns it off |
| `remove_online` | `1` | skip pop-ups that need the internet |

The positions the pad presses on the game's hidden fight controls are in `data/layout.txt` (pixel numbers; the default
`layout = auto` works them out from the screen size, so most people never open it).

Builds before this one kept `settings.txt` inside `data/`; its cursor and cheat values are carried over the first time
the new build runs, and the button controls start at the defaults above.

## Changing the cursor picture

The menu cursor is `src/assets/cursor.png`, baked into a small texture (`src/assets/cursor.rgba`) that is compiled into
the game. To use a different picture, replace the PNG and run `python3 tools/make_cursor.py` (needs Pillow), then
rebuild. The arrow's tip becomes the click point; the script finds it automatically. `HEIGHT` at the top of the script is the
cursor's height in pixels on a 480-line screen (20).

## Saves

The game writes its profile on nearly every click, and each save has a companion `.hash` file; a pair that does not
match is treated as tampering and thrown away. Saves are written by a background thread: each file goes to a temporary
file, is flushed to the card, and only then replaces the old one, with a save and its `.hash` replaced together, so a
power cut or a kill leaves the previous save rather than an empty one. The launcher's stop signals (SIGTERM, SIGINT,
SIGHUP) now let the game finish its pending writes before it exits. Your saves live in `ports/shadowfight2/data/ram/`
(and `data/device_id`, which the game keys them to): keep them when you update the port by copying a new build over the
old folder, and don't delete them.

## If it does not start

Send `ports/shadowfight2/log.txt` and `ports/shadowfight2/data/debug.log`. Crashes print the faulting address both as a
real address and as a link-time address (for Ghidra, see `docs/RE_NOTES.md`). If the build itself fails, send
`ShadowFight2-MakePort-error.log` (Windows) or `~/sf2/work/build.log` (Linux).

## What differs from the Vita port

- Platform layer: `src/platform/r36s.c` (mmap, SDL2, GLES2, audio, input, cursor overlay) replaces the kubridge/vitaGL one.
- `src/s3e/` is the Vita code with the screen size made dynamic, the input rewritten for a pad plus cursor, and a
  case-insensitive file fallback.
- The fight HUD discs and joystick are erased from the textures and never drawn.

## Credits and licences

- **[franciscoclou/shadowfight2-vita](https://github.com/franciscoclou/shadowfight2-vita)** (MIT): the original port
  this one is built from. Releases: <https://github.com/franciscoclou/shadowfight2-vita/releases>
- **Shadow Fight 2** belongs to Nekki. You supply your own copy; nothing from the game is distributed here.
- [SDL2](https://libsdl.org) (zlib licence) and [zlib](https://zlib.net) (zlib licence) are built from source by the
  builder. [minimp3](https://github.com/lieff/minimp3) (CC0-1.0) is included in `src/third_party`.

The port's own code is MIT licensed (see `LICENSE`). The `licenses/` folder is inherited from the Vita project and also
lists libraries (vitaGL and others) that only the Vita build uses.
