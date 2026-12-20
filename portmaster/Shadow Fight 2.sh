#!/bin/bash
# PORTMASTER: shadowfight2.zip, Shadow Fight 2.sh
#
# Shadow Fight 2 (R36S / dArkOS build of shadowfight2-vita, MIT) - PortMaster launcher.
#
# The port never ships game files. The builder (see README.md) unpacks the player's own APK
# into ports/shadowfight2/data/. The game's code is 32-bit ARM, so the binary is armhf and
# needs the 32-bit loader plus SDL2 and the Mali GLES/EGL/gbm libraries in 32-bit form.

# shellcheck disable=SC1090,SC1091,SC2154

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source "$controlfolder/control.txt"
[ -f "$controlfolder/tasksetter" ]          && source "$controlfolder/tasksetter"
[ -f "$controlfolder/device_info.txt" ]     && source "$controlfolder/device_info.txt"
[ -f "$controlfolder/mod_${CFW_NAME}.txt" ] && source "$controlfolder/mod_${CFW_NAME}.txt"

get_controls

GAMEDIR="/$directory/ports/shadowfight2"
BINARY="shadowfight2.armhf"
cd "$GAMEDIR" || exit 1

: > "$GAMEDIR/log.txt"
exec > >(tee "$GAMEDIR/log.txt") 2>&1

echo "Shadow Fight 2 (R36S build) launcher starting"
echo "sys: uname: $(uname -rm 2>/dev/null)"
echo "sys: cfw: ${CFW_NAME:-unknown} device: ${DEVICE_NAME:-unknown} arch: ${DEVICE_ARCH:-unknown}"
echo "sys: mem: $(grep -E '^Mem(Total|Available)' /proc/meminfo 2>/dev/null | tr -s ' \n' ' ')"
echo "sys: glibc: $(ldd --version 2>/dev/null | head -n 1)"

# A message on the device's own screen (the log is not visible there).
CUR_TTY=/dev/tty0
[ -w "$CUR_TTY" ] || CUR_TTY=/dev/tty1
show_screen() {
  $ESUDO chmod 666 "$CUR_TTY" 2>/dev/null
  printf "\033c" > "$CUR_TTY"
  cat > "$CUR_TTY"
  sleep "${1:-10}"
  printf "\033c" > "$CUR_TTY"
}

# --- game data -----------------------------------------------------------
if [ ! -f "$GAMEDIR/data/ShadowFight2.s3e.raw" ]; then
  echo "Game data check failed: data/ShadowFight2.s3e.raw is missing"
  show_screen 15 <<EOS
  Shadow Fight 2 - game data not found
  Missing: ports/shadowfight2/data/ShadowFight2.s3e.raw
  Build the game data on a PC from your own
  APK and copy the data folder there.
  See README.md.
EOS
  pm_finish
  exit 1
fi

# --- 32-bit support ---------------------------------------------------------
# The game's code is ARMv7. The R36S cores run it natively, but the system needs the 32-bit
# loader and 32-bit libraries. Look in the places 32-bit libs are usually kept.
LIBDIRS=""
for d in /usr/lib/arm-linux-gnueabihf /lib/arm-linux-gnueabihf /usr/lib32 /lib32 \
         /usr/lib/arm-linux-gnueabihf/mali /usr/local/lib32 /opt/system/lib32 \
         /usr/lib/arm-linux-gnueabihf/pulseaudio; do
  [ -d "$d" ] && LIBDIRS="$LIBDIRS:$d"
done
LIBDIRS="${LIBDIRS#:}"
LOADER=""
for l in /lib/ld-linux-armhf.so.3 /lib/arm-linux-gnueabihf/ld-linux-armhf.so.3 \
         /usr/lib/arm-linux-gnueabihf/ld-linux-armhf.so.3 /lib32/ld-linux-armhf.so.3; do
  [ -e "$l" ] && LOADER="$l" && break
done
echo "sys: 32-bit loader: ${LOADER:-NOT FOUND}"
echo "sys: 32-bit lib dirs: ${LIBDIRS:-none}"
if [ -z "$LOADER" ]; then
  show_screen 20 <<EOS
  Shadow Fight 2 - no 32-bit support found
  This system has no 32-bit ARM loader
  (ld-linux-armhf.so.3), so the game cannot
  start. See README.md, "32-bit libraries".
EOS
  pm_finish
  exit 1
fi

# System libs first (they match the Mali driver); the SDL2 the builder bundled is the fallback.
export LD_LIBRARY_PATH="${LIBDIRS}:$GAMEDIR/libs.armhf${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
echo "sys: LD_LIBRARY_PATH=$LD_LIBRARY_PATH"

$ESUDO chmod +x "$GAMEDIR/$BINARY"

# Which libraries can't be found? (the loader itself prints it; this never starts the game)
MISSING="$(LD_TRACE_LOADED_OBJECTS=1 "./$BINARY" 2>&1 | grep -i 'not found' | tr -s ' \t' ' ' | tr '\n' ';')"
if [ -n "$MISSING" ]; then
  echo "sys: missing libraries: $MISSING"
  show_screen 25 <<EOS
  Shadow Fight 2 - missing 32-bit libraries
  $MISSING
  See README.md, "32-bit libraries".
EOS
  pm_finish
  exit 1
fi

export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"
rm -f "$GAMEDIR/data/error.txt"

pm_platform_helper "$GAMEDIR/$BINARY" >/dev/null 2>&1

# gptokeyb only provides Hotkey + Start to quit; the game reads the pad through SDL itself.
$GPTOKEYB "$BINARY" &
"./$BINARY"
status=$?
echo "game exited with status $status"

if [ -s "$GAMEDIR/data/error.txt" ]; then
  show_screen 20 < "$GAMEDIR/data/error.txt"
fi

pm_finish
