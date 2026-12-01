#!/bin/sh
# LEGO Ninjago: Tournament - Android so-loader port, NextUI (H700 / BaseOS) pak
# https://github.com/AfricaEE112/ninjago-tournament-port
PAK="$(cd "$(dirname "$0")" && pwd)"
cd "$PAK" || exit 1
exec > "$PAK/log.txt" 2>&1

echo "=== LEGO Ninjago Tournament port @VERSION@ - $(date)"
echo "platform=${PLATFORM:-?} device=${DEVICE:-?}"
cat /etc/baseos-release 2>/dev/null
uname -a
echo "--- 32-bit runtime"
ls -la /lib/ld-linux-armhf.so.3 /usr/lib/ld-linux-armhf.so.3 2>&1
ls /usr/lib32 2>&1 | tr '\n' ' '; echo
echo "--- pak"
ls -la "$PAK"

LOADER=""
for l in /lib/ld-linux-armhf.so.3 /usr/lib/ld-linux-armhf.so.3 /usr/lib32/ld-linux-armhf.so.3; do
  [ -e "$l" ] && { LOADER="$l"; break; }
done
if [ -z "$LOADER" ]; then
  echo "ERROR: no 32-bit (armhf) loader on this system"
  exit 1
fi
if ! ls "$PAK"/main.*.obb >/dev/null 2>&1; then
  echo "ERROR: the game data is missing - copy your main.1057.com.lego.ninjago.toe.obb into $PAK"
  exit 1
fi
if [ ! -f "$PAK/libLEGO_M1.so" ] && ! ls "$PAK"/*.apk >/dev/null 2>&1; then
  echo "ERROR: copy your LEGO Ninjago Tournament .apk into $PAK"
  exit 1
fi

echo "--- inherited SDL settings"
env | grep -E "^SDL_|^LD_"
# system 32-bit libraries first, our copies only as a fallback
export LD_LIBRARY_PATH="/usr/lib32:/lib32:$PAK/libs"
# NextUI exports the 64-bit /usr/lib/libEGL.so here, which a 32-bit program cannot load:
# always point SDL at the 32-bit Mali EGL/GLES instead
unset SDL_VIDEO_EGL_DRIVER SDL_VIDEO_GL_DRIVER
for d in /usr/lib32 /lib32; do
  [ -e "$d/libEGL.so.1" ] && [ -z "$SDL_VIDEO_EGL_DRIVER" ] && export SDL_VIDEO_EGL_DRIVER="$d/libEGL.so.1"
  [ -e "$d/libGLESv2.so.2" ] && [ -z "$SDL_VIDEO_GL_DRIVER" ] && export SDL_VIDEO_GL_DRIVER="$d/libGLESv2.so.2"
done
[ -z "$SDL_VIDEO_EGL_DRIVER" ] && [ -e /usr/lib32/libmali.so.0 ] && export SDL_VIDEO_EGL_DRIVER=/usr/lib32/libmali.so.0
[ -z "$SDL_VIDEO_GL_DRIVER" ] && [ -e /usr/lib32/libmali.so.0 ] && export SDL_VIDEO_GL_DRIVER=/usr/lib32/libmali.so.0
export HOME="$PAK/data"
mkdir -p "$HOME"

# full CPU speed while playing
GOV=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
OLD_GOV=$(cat $GOV 2>/dev/null)
echo performance > $GOV 2>/dev/null

echo "--- starting ($LOADER)"
"$LOADER" "$PAK/ninjago" "$PAK"
RC=$?
echo "=== exit code $RC"
if [ $RC -eq 3 ]; then
  echo "--- video init failed, retrying with libmali directly"
  export SDL_VIDEO_EGL_DRIVER=/usr/lib32/libmali.so.0 SDL_VIDEO_GL_DRIVER=/usr/lib32/libmali.so.0
  "$LOADER" "$PAK/ninjago" "$PAK"
  echo "=== exit code $?"
fi

[ -n "$OLD_GOV" ] && echo "$OLD_GOV" > $GOV 2>/dev/null
sync
