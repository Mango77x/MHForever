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
for p in "$A"/mhfu* "$A"/mhf1* "$A"/mhf2* "$A"/mhp3* "$A"/mhdos* "$A"/mhf_3ds_play "$A"/mhf_wiiu_play "$A"/MHForever-window "$A"/code/*.so; do
  [ -f "$p" ] || continue
  n=$(ldd "$p" | grep -c 'not found' || true)
  [ "$n" = 0 ] || { echo "FAIL: $(basename "$p") misses $n libraries"; missing=1; }
done
[ $missing = 0 ] || exit 1
echo "MHForever $V; every program finds its libraries"

# MH4U_IMAGES: the cartridges to boot, separated by |, in the order of the title ids in code/.
if [ -n "${MH4U_IMAGES:-}" ] && [ -f "$A/mhf_3ds_play" ]; then
  IFS='|' read -r -a images <<< "$MH4U_IMAGES"
  codes=($(ls "$A"/code/0004*.so | sort))
  [ ${#codes[@]} -ge ${#images[@]} ] || { echo "FAIL: ${#codes[@]} 3DS code libraries for ${#images[@]} cartridges"; exit 1; }
  unset WAYLAND_DISPLAY
  Xvfb :97 -listen tcp -screen 0 1600x1200x24 > "$W/xvfb.log" 2>&1 &
  XV=$!
  sleep 2
  for i in "${!images[@]}"; do
    id=$(basename "${codes[$i]}" .so)
    set +e
    DISPLAY=127.0.0.1:97 SDL_VIDEO_DRIVER=x11 SDL_AUDIO_DRIVER=dummy MHF_MENU_SHOT="300,$W/menu-$id.ppm,n" timeout 600 \
      "$A/mhf_3ds_play" "${images[$i]}" --code "${codes[$i]}" --data "$W/run$i" --hidden --frames 400 > "$W/run$i.log" 2>&1
    code=$?
    set -e
    size=$(stat -c %s "$W/menu-$id.ppm" 2> /dev/null || echo 0)
    [ $code = 0 ] && [ "$size" -gt 100000 ] || { kill $XV 2> /dev/null; echo "FAIL: 4 Ultimate $id did not reach its menu (exit $code)"; tail "$W/run$i.log"; exit 1; }
    cp "$W/menu-$id.ppm" "$OUT/smoke-menu-linux-$id.ppm"
    echo "4 Ultimate $id boots hidden and its in-game menu draws"
  done
  kill $XV 2> /dev/null || true
fi

# WIIU_IMAGES: the Wii U discs to boot, the same way.
if [ -n "${WIIU_IMAGES:-}" ] && [ -f "$A/mhf_wiiu_play" ]; then
  IFS='|' read -r -a images <<< "$WIIU_IMAGES"
  codes=($(ls "$A"/code/0005*.so | sort))
  [ ${#codes[@]} -ge ${#images[@]} ] || { echo "FAIL: ${#codes[@]} Wii U code libraries for ${#images[@]} discs"; exit 1; }
  for i in "${!images[@]}"; do
    id=$(basename "${codes[$i]}" .so)
    mkdir -p "$W/wiiu$i"
    SDL_AUDIO_DRIVER=dummy timeout 900 xvfb-run -a -s "-screen 0 1600x1200x24" "$A/mhf_wiiu_play" "${images[$i]}" --code "${codes[$i]}" \
      --data "$W/runwiiu$i" --hidden --frames 900 --dump "$W/wiiu$i" --every 300 > "$W/runwiiu$i.log" 2>&1 \
      || { echo "FAIL: 3 Ultimate for Wii U $id stopped"; tail "$W/runwiiu$i.log"; exit 1; }
    colours=0
    for p in "$W/wiiu$i"/*; do c=$(od -An -v -tu1 -w997 -j1024 "$p" | awk '{print $1}' | sort -u | wc -l); [ "$c" -gt "$colours" ] && colours=$c; done
    [ "$colours" -gt 16 ] || { echo "FAIL: 3 Ultimate for Wii U $id draws nothing"; exit 1; }
    echo "3 Ultimate for Wii U $id boots hidden and draws"
  done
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
