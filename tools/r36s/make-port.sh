#!/usr/bin/env bash
# One command to turn your own Shadow Fight 2 1.9.38 APK into a ready-to-copy R36S port folder.
#
#   bash tools/r36s/make-port.sh /path/to/shadowfight2.apk
#   SF_APK=/mnt/c/.../shadowfight2.apk bash tools/r36s/make-port.sh     (the Windows launcher does this)
#
# Run it inside WSL (Ubuntu 22.04 or newer) or any Debian/Ubuntu box. It skips whatever is already
# done, so if it stops (a download, say) you can run it again. Output: ~/sf2/ShadowFight2_port_ready/
# (copy its CONTENTS into the SD card's ports folder). No game files ever enter this repository.
set -euo pipefail
cd "$(dirname "$0")/../.."
REPO="$PWD"
APK="${1:-${SF_APK:-}}"
BASE="${SF_BASE:-$HOME/sf2}"
WORK="$BASE/work"
PREFIX="$WORK/prefix"
OUT="${SF_OUT:-$BASE/ShadowFight2_port_ready}"
SDL_VER="${SDL_VER:-2.30.9}"
ZLIB_VER="${ZLIB_VER:-1.3.1}"
CROSS=arm-linux-gnueabihf
# Output style: one "[n/6] Title" line per step, indented detail under it, no progress bars, no
# compiler spew (that goes to $WORK/*.log and is only shown if something fails).
STEP_NO=0
step() { [ "$STEP_NO" -eq 0 ] || echo; STEP_NO=1; printf '[%s] %s\n' "${1%% *}" "${1#* }"; }
info() { printf '  %s\n' "$*"; }
die() { printf '\nERROR: %s\n' "$*" >&2; exit 1; }
# run_quiet <log> <what failed> <command...>: output to the log, last lines shown on failure
run_quiet() {
  local log="$1" what="$2"; shift 2
  "$@" >"$log" 2>&1 || { echo; tail -n 25 "$log" | sed 's/^/    | /'; die "$what failed (full output: $log)"; }
}

[ -n "$APK" ] || die 'usage: make-port.sh "/path/to/shadowfight2.apk"   (WSL paths look like /mnt/c/...)'
[ -f "$APK" ] || die "APK not found: $APK"
mkdir -p "$WORK"

step "1/6 Build tools"
SUDO=""; [ "$(id -u)" -eq 0 ] || SUDO="sudo -n"   # no password prompt: the Windows launcher installs packages as root first
need=""
for c in cmake make ${CROSS}-gcc pkg-config curl unzip zip python3; do command -v "$c" >/dev/null || need="$need $c"; done
if [ -n "$need" ] || [ ! -e /usr/include/gbm.h ] || [ ! -e /usr/include/alsa/asoundlib.h ]; then
  info "installing missing packages${need:+ ($need)}..."
  run_quiet "$WORK/apt-update.log" "apt-get update (cannot install packages without root; run once in Ubuntu: sudo apt-get install -y build-essential cmake pkg-config curl unzip zip python3 gcc-arm-linux-gnueabihf libc6-dev-armhf-cross libdrm-dev libgbm-dev libasound2-dev)" \
    $SUDO apt-get update -qq
  run_quiet "$WORK/apt-install.log" "installing packages" \
    $SUDO apt-get install -y -qq --no-install-recommends build-essential cmake make pkg-config curl ca-certificates \
      unzip zip python3 gcc-${CROSS} libc6-dev-armhf-cross libdrm-dev libgbm-dev libasound2-dev
else
  info "all present"
fi
command -v ${CROSS}-gcc >/dev/null || die "the ARM cross compiler (gcc-${CROSS}) did not install"

step "2/6 Game data from your APK"
DATA="$WORK/data"
if [ ! -f "$DATA/.complete" ]; then
  # unpacks the APK (checks it is 1.9.38) and downloads ~300 MB of content packs from Nekki's own servers.
  info "unpacking your APK and downloading the content packs (about 300 MB)..."
  python3 -I tools/make_game_data.py "$APK" -o "$DATA" || die "the game data step failed; read the lines above"
  [ -f "$DATA/ShadowFight2.s3e.raw" ] || die "the game data was not produced; read the lines above"
  touch "$DATA/.complete"
else
  info "already done, skipping"
fi

fetch() {  # fetch <out> <url>...
  local out="$1"; shift
  [ -s "$out" ] && return 0
  info "downloading $(basename "$out")..."
  for u in "$@"; do curl -fsSL --retry 3 -o "$out.part" "$u" && mv "$out.part" "$out" && return 0; done
  die "could not download $(basename "$out")"
}

step "3/6 zlib (32-bit ARM)"
if [ ! -f "$PREFIX/lib/libz.a" ]; then
  fetch "$WORK/zlib.tar.gz" "https://github.com/madler/zlib/releases/download/v$ZLIB_VER/zlib-$ZLIB_VER.tar.gz" \
                            "https://zlib.net/zlib-$ZLIB_VER.tar.gz"
  rm -rf "$WORK/zlib-src" && mkdir -p "$WORK/zlib-src" && tar -xzf "$WORK/zlib.tar.gz" -C "$WORK/zlib-src" --strip-components=1
  info "compiling..."
  run_quiet "$WORK/zlib-build.log" "building zlib" bash -c \
    "cd '$WORK/zlib-src' && CC=${CROSS}-gcc CFLAGS='-O2 -fPIC' ./configure --prefix='$PREFIX' --static && make -j$(nproc) && make install"
else info "already built, skipping"; fi

step "4/6 SDL2 (32-bit ARM: KMSDRM, GLES2, ALSA)"
if [ ! -f "$PREFIX/lib/libSDL2-2.0.so.0" ]; then
  fetch "$WORK/sdl2.tar.gz" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VER/SDL2-$SDL_VER.tar.gz" \
                            "https://libsdl.org/release/SDL2-$SDL_VER.tar.gz"
  rm -rf "$WORK/sdl-src" && mkdir -p "$WORK/sdl-src" && tar -xzf "$WORK/sdl2.tar.gz" -C "$WORK/sdl-src" --strip-components=1
  info "configuring and compiling (a few minutes the first time)..."
  ( cd "$WORK/sdl-src" && ./configure --host=${CROSS} --prefix="$PREFIX" \
      --disable-static --enable-shared \
      --enable-video-kmsdrm --enable-kmsdrm-shared --enable-video-opengles2 --enable-video-opengles \
      --disable-video-x11 --disable-video-wayland --disable-video-opengl --disable-video-vulkan \
      --disable-video-rpi --disable-pulseaudio --disable-esd --disable-jack --disable-pipewire \
      --disable-sndio --disable-arts --disable-nas --enable-alsa --enable-alsa-shared \
      --disable-dbus --disable-ime --disable-ibus --disable-fcitx --disable-libudev >"$WORK/sdl-configure.log" 2>&1 \
      || { echo; tail -n 25 "$WORK/sdl-configure.log" | sed 's/^/    | /'; die "SDL2 configure failed (full output: $WORK/sdl-configure.log)"; }
    # KMSDRM must load libdrm/libgbm at run time from the device (they only exist for x86 here). If
    # configure linked them directly instead, undo that before anything is compiled.
    if ! grep -q 'define SDL_VIDEO_DRIVER_KMSDRM_DYNAMIC ' include/SDL_config.h; then
      info "KMSDRM set to load libdrm/libgbm at run time"
      sed -i -E 's/ -ldrm( |$)/ /g; s/ -lgbm( |$)/ /g' Makefile
      printf '\n#define SDL_VIDEO_DRIVER_KMSDRM_DYNAMIC "libdrm.so.2"\n#define SDL_VIDEO_DRIVER_KMSDRM_DYNAMIC_GBM "libgbm.so.1"\n' >> include/SDL_config.h
    fi
    grep -q 'define SDL_VIDEO_DRIVER_KMSDRM 1' include/SDL_config.h \
      || die "SDL2 was built without KMSDRM (libdrm-dev / libgbm-dev headers missing?): the game could not open a screen"
    make -j"$(nproc)" >"$WORK/sdl-build.log" 2>&1 && make install >>"$WORK/sdl-build.log" 2>&1 ) \
    || { echo; tail -n 25 "$WORK/sdl-build.log" | sed 's/^/    | /'; die "building SDL2 failed (full output: $WORK/sdl-build.log)"; }
else info "already built, skipping"; fi

step "5/6 Compile the game"
run_quiet "$WORK/cmake-configure.log" "configuring the game build" \
  cmake -S "$REPO" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=arm \
    -DCMAKE_C_COMPILER=${CROSS}-gcc -DCMAKE_ASM_COMPILER=${CROSS}-gcc \
    -DSF_SDL2_PREFIX="$PREFIX" -DSF_ZLIB_PREFIX="$PREFIX"
# Show one short line per source file; everything else (warnings included) goes to build.log.
: >"$WORK/build.log"   # exists before the progress display first reads it
cmake --build "$WORK/build" -j"$(nproc)" >"$WORK/build.log" 2>&1 &
BUILD_PID=$!
SHOWN=0
show_new() {   # print the "[ 42%] file.c" lines that have appeared since last time
  local line
  while IFS= read -r line; do printf '  %s\n' "$line"; SHOWN=$((SHOWN + 1)); done \
    < <(sed -nE 's#^\[ *([0-9]+)%\] Building [A-Z]+ object CMakeFiles/[^/]*\.dir/(.*)\.o$#[\1%] \2#p' "$WORK/build.log" | tail -n +$((SHOWN + 1)))
}
while kill -0 "$BUILD_PID" 2>/dev/null; do show_new; sleep 1; done
wait "$BUILD_PID" || {
  show_new
  echo; grep -E 'error|undefined reference' "$WORK/build.log" | head -n 15 | sed 's/^/    | /'
  die "the game failed to compile (full output: $WORK/build.log)"
}
BIN="$WORK/build/shadowfight2.armhf"
[ -f "$BIN" ] || die "the build did not produce shadowfight2.armhf"
show_new
[ "$SHOWN" -gt 0 ] || info "nothing to recompile"
WARNS=$(grep -c 'warning:' "$WORK/build.log" || true)
info "built shadowfight2.armhf ($(( $(stat -c %s "$BIN") / 1024 )) KB, 32-bit ARM)"
[ "${WARNS:-0}" -eq 0 ] || info "$WARNS compiler warnings (see $WORK/build.log)"

step "6/6 Assemble the port folder"
rm -rf "$OUT" && mkdir -p "$OUT/shadowfight2/libs.armhf"
cp "$REPO/portmaster/Shadow Fight 2.sh" "$OUT/"
sed -i 's/\r$//' "$OUT/Shadow Fight 2.sh"   # LF line endings: the device shell chokes on CRLF
chmod +x "$OUT/Shadow Fight 2.sh"
[ -f "$OUT/Shadow Fight 2.sh" ] || die "the launcher script did not get copied"
cp "$REPO/portmaster/shadowfight2/port.json" "$OUT/shadowfight2/"
cp "$REPO/README.md" "$OUT/shadowfight2/README.md"
${CROSS}-strip -o "$OUT/shadowfight2/shadowfight2.armhf" "$BIN"
cp "$BIN" "$WORK/shadowfight2.armhf.unstripped"     # keep: crash addresses need it
# a real file under the exact name the binary asks for (links do not survive the copy out of WSL to Windows)
cp -L "$PREFIX/lib/libSDL2-2.0.so.0" "$OUT/shadowfight2/libs.armhf/libSDL2-2.0.so.0"
cp -r "$DATA" "$OUT/shadowfight2/data" && rm -f "$OUT/shadowfight2/data/.complete"
cat > "$OUT/START HERE.txt" <<'EOT'
Copy "Shadow Fight 2.sh" and the whole "shadowfight2" folder into the "ports" folder of your SD card
(usually inside roms/ or roms2/), eject, restart EmulationStation, and launch Shadow Fight 2 from Ports.
After the first run, ports/shadowfight2/settings.txt holds the button controls and settings (cursor speed, cheats, ...).
Updating? Copy over the old folder and keep
ports/shadowfight2/data/ram (your saves).
If it does not start, send ports/shadowfight2/log.txt and ports/shadowfight2/data/debug.log.
EOT
echo
echo "Done. Copy the CONTENTS of this folder into the ports folder on your SD card:"
echo "  $OUT"
