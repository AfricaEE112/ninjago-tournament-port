#!/bin/bash
# LEGO Ninjago: Tournament - Android so-loader port for PortMaster (EXPERIMENTAL, untested)
# Put your .apk and main.1057.com.lego.ninjago.toe.obb into ports/ninjago/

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
if [ -f "$controlfolder/control.txt" ]; then
  source "$controlfolder/control.txt"
  [ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
  get_controls
fi

SCRIPTDIR="$(cd "$(dirname "$0")" && pwd)"
GAMEDIR="$SCRIPTDIR/ninjago"
[ -d "$GAMEDIR" ] || GAMEDIR="/$directory/ports/ninjago"
cd "$GAMEDIR" || exit 1
exec > "$GAMEDIR/log.txt" 2>&1

echo "=== LEGO Ninjago Tournament port - $(date)"
echo "CFW: ${CFW_NAME:-unknown}  device: ${DEVICE_NAME:-unknown}  arch: $(uname -m)"
echo "--- 32-bit (armhf) support check"
ls -la /lib/ld-linux-armhf.so.3 /lib32 /usr/lib32 /usr/lib/arm-linux-gnueabihf 2>&1 | head -20
for d in /usr/lib32 /lib32 /usr/lib/arm-linux-gnueabihf "$GAMEDIR/libs"; do
  ls "$d" 2>/dev/null | grep -E "SDL2-2.0|GLESv2|EGL|mali" | sed "s#^#  $d/#"
done
echo "--- files"
ls -la "$GAMEDIR"

if [ ! -e /lib/ld-linux-armhf.so.3 ]; then
  echo "ERROR: this firmware has no 32-bit (armhf) runtime, the port cannot run here."
  exit 1
fi
if [ ! -f "$GAMEDIR/libLEGO_M1.so" ] && ! ls "$GAMEDIR"/*.apk >/dev/null 2>&1; then
  echo "ERROR: copy your LEGO Ninjago Tournament .apk into $GAMEDIR"
  exit 1
fi
if ! ls "$GAMEDIR"/main.*.obb >/dev/null 2>&1; then
  echo "ERROR: main.1057.com.lego.ninjago.toe.obb is missing - copy it into $GAMEDIR"
  exit 1
fi

export LD_LIBRARY_PATH="$GAMEDIR/libs:/usr/lib32:/lib32:/usr/lib/arm-linux-gnueabihf:$LD_LIBRARY_PATH"
export SDL_GAMECONTROLLERCONFIG="${sdl_controllerconfig:-$SDL_GAMECONTROLLERCONFIG}"
[ -n "$ESUDO" ] && $ESUDO chmod 666 /dev/uinput 2>/dev/null
chmod +x "$GAMEDIR/ninjago"

command -v pm_platform_helper >/dev/null && pm_platform_helper "$GAMEDIR/ninjago"
echo "--- starting"
./ninjago "$GAMEDIR"
echo "=== exit code $?"
command -v pm_finish >/dev/null && pm_finish
