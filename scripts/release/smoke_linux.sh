#!/bin/bash
# The Linux half of `release.py smoke`, run in WSL, in /tmp only: the archive's programs find their libraries, the CLI
# reports the version, 4 Ultimate boots hidden on a virtual display (never the desktop), and the latest published
# release updates to this one with its own CLI through a file:// release, leaving only the launcher's files beside app/.
# Usage: smoke_linux.sh <linux.env written by release.py>
set -euo pipefail
source "$1"
W=$(mktemp -d /tmp/mhf-smoke.XXXXXX)
trap 'rm -rf "$W"' EXIT
export MHF_DATA_DIR=$W/data MHF_SAVES_DIR=$W/saves
unset MHF_UPDATE_URL

tar xzf "$ARCHIVE" -C "$W"
X=$W/MHForever-$V
A=$X; [ -d "$X/app" ] && A=$X/app
echo "beside the launcher: $(cd "$X" && ls -A | tr '\n' ' ')"
[ "$("$X/MHForever-cli" --version)" = "MHForever $V" ] || { echo "FAIL: the archive's CLI is not $V"; exit 1; }
[ "$("$X/MHForever" --version)" = "MHForever $V" ] || { echo "FAIL: the starter does not reach the CLI"; exit 1; }
missing=0
for p in "$A"/mhfu* "$A"/mhf1* "$A"/mhf_3ds_play "$A"/MHForever-window "$A"/code/*.so; do
  [ -f "$p" ] || continue
  n=$(ldd "$p" | grep -c 'not found' || true)
  [ "$n" = 0 ] || { echo "FAIL: $(basename "$p") misses $n libraries"; missing=1; }
done
[ $missing = 0 ] || exit 1
echo "MHForever $V; every program finds its libraries"

if [ -n "${MH4U_IMAGE:-}" ] && [ -f "$A/mhf_3ds_play" ]; then
  unset WAYLAND_DISPLAY
  Xvfb :97 -listen tcp -screen 0 1600x1200x24 > "$W/xvfb.log" 2>&1 &
  XV=$!
  sleep 2
  set +e
  DISPLAY=127.0.0.1:97 SDL_VIDEO_DRIVER=x11 SDL_AUDIO_DRIVER=dummy MHF_MENU_SHOT="300,$W/menu.ppm,n" timeout 600 \
    "$A/mhf_3ds_play" "$MH4U_IMAGE" --code "$(ls "$A"/code/*.so | head -1)" --data "$W/run" --hidden --frames 400 > "$W/run.log" 2>&1
  code=$?
  set -e
  kill $XV 2> /dev/null || true
  size=$(stat -c %s "$W/menu.ppm" 2> /dev/null || echo 0)
  [ $code = 0 ] && [ "$size" -gt 100000 ] || { echo "FAIL: 4 Ultimate did not reach its menu (exit $code)"; tail "$W/run.log"; exit 1; }
  cp "$W/menu.ppm" "$OUT/smoke-menu-linux.ppm"
  echo "4 Ultimate boots hidden and its in-game menu draws (smoke-menu-linux.ppm)"
fi

echo "== update $PREV -> $V"
mkdir -p "$W/old"
tar xzf "$PREV_ARCHIVE" -C "$W/old"
O=$W/old/MHForever-$PREV
mkdir -p "$O/memstick/PSP/SAVEDATA" && echo save > "$O/memstick/PSP/SAVEDATA/test.bin"
if [ "$REAL_UPDATE" != 1 ]; then
  cat > "$W/latest.json" << EOF
{"tag_name":"v$V","html_url":"https://github.com/Mango77x/MHForever/releases/tag/v$V","assets":[{"name":"$(basename "$ARCHIVE")",
"size":$(stat -c %s "$ARCHIVE"),"digest":"sha256:$(sha256sum "$ARCHIVE" | cut -d' ' -f1)","browser_download_url":"file://$ARCHIVE"}]}
EOF
  export MHF_UPDATE_URL="file://$W/latest.json"
fi
"$O/MHForever-cli" --update > "$W/update.log" 2>&1 || true
grep -q "$V is installed" "$W/update.log" || { echo "FAIL: the $PREV updater did not install $V"; tail -3 "$W/update.log"; exit 1; }
unset MHF_UPDATE_URL
"$O/MHForever-cli" --list > /dev/null 2>&1 # its first start tidies what the update left
[ "$("$O/MHForever-cli" --version)" = "MHForever $V" ] || { echo "FAIL: after the update the CLI is not $V"; exit 1; }
[ "$(cat "$O/memstick/PSP/SAVEDATA/test.bin")" = save ] || { echo "FAIL: the update touched the player's files"; exit 1; }
if [ -d "$O/app" ]; then
  extra=$(cd "$O" && ls -A | grep -vxE 'MHForever|MHForever-cli|README.txt|app|memstick' || true)
  [ -z "$extra" ] || { echo "FAIL: left beside the launcher after the update: $extra"; exit 1; }
fi
echo "$PREV updates to $V; beside the launcher: $(cd "$O" && ls -A | tr '\n' ' ')"
echo LINUX_SMOKE_DONE
