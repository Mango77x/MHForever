#!/bin/bash
# The Linux half of `release.py build`, run in WSL: the release commit's sources into $TREE/src, the generated code and
# the launcher's UI from the Windows checkout, every Linux build folder, then the archive into $OUT.
# Usage: build_linux.sh <linux.env written by release.py>
set -euo pipefail
source "$1"
export CCACHE_DIR=$TREE/ccache CCACHE_BASEDIR=$TREE CCACHE_NOHASHDIR=1 CCACHE_MAXSIZE=5G # with ccache in release.toml

echo "== sources"
rm -rf "$TREE/src.new" && mkdir -p "$TREE/src.new" && tar xf "$SRC_TAR" -C "$TREE/src.new"
grep -m1 "project(MHForever" "$TREE/src.new/CMakeLists.txt"
! grep -q $'\r' "$TREE/src.new/CMakeLists.txt"
# No -t: files that did not change keep their times, so only what changed is rebuilt.
rsync -rlp --checksum --delete --exclude user_data --exclude launcher/ui/dist "$TREE/src.new/" "$TREE/src/"
rm -rf "$TREE/src.new"
# The UI is built on Windows (npm); the Linux build folders use npm-noop and take the result.
mkdir -p "$TREE/src/launcher/ui/dist"
cmp -s "$WT/launcher/ui/dist/index.html" "$TREE/src/launcher/ui/dist/index.html" \
  || cp "$WT/launcher/ui/dist/index.html" "$TREE/src/launcher/ui/dist/index.html"

echo "== generated code"
for pair in "${GENERATED[@]}"; do
  rsync -r --checksum --delete "$WT/user_data/generated/${pair%%:*}/" "$TREE/${pair##*:}/"
done

for pair in "${BUILDS[@]}"; do
  b=${pair%%:*}
  targets=${pair#*:} # the folder's games; empty in the launcher's folder: all
  echo "== $b"
  # shellcheck disable=SC2086
  nice -n 19 cmake -S "$TREE/src" -B "$TREE/$b" $CMAKE_OPTIONS > "$TREE/$b.cfg.log" 2>&1 || { tail "$TREE/$b.cfg.log"; exit 1; }
  # shellcheck disable=SC2086
  nice -n 19 cmake --build "$TREE/$b" -j8 ${targets:+--target $targets} > "$TREE/$b.build.log" 2>&1 || { grep -E "error|FAILED" "$TREE/$b.build.log" | head; exit 1; }
  tail -1 "$TREE/$b.build.log"
  free_mb=$(df -m --output=avail /mnt/c | tail -1 | tr -d ' ')
  echo "free on C: ${free_mb} MB"
  [ "$free_mb" -gt "$MIN_FREE_MB" ] || { echo "STOPPED: C: is almost full (the WSL disk grows into it)"; exit 1; }
done

echo "== archive"
cd "$TREE/src"
rm -rf "$TREE/webkit-bundle" && python3 scripts/bundle_webkit_linux.py --out "$TREE/webkit-bundle"
rm -rf "$TREE/out" && mkdir -p "$TREE/out"
python3 scripts/package_release.py --platform linux --version "$V" --launcher "$LAUNCHER/MHForever" \
  --launcher-window "$LAUNCHER/MHForever-window" --launcher-cli "$LAUNCHER/MHForever-cli" --webkit-bundle "$TREE/webkit-bundle" \
  "${PACKAGE[@]}" --fonts "$LAUNCHER/fonts" --out "$TREE/out"
[ "$("$LAUNCHER/MHForever-cli" --version)" = "MHForever $V" ] || { echo "the built CLI is not $V"; exit 1; }
cp "$TREE/out/MHForever-$V-linux-x64.tar.gz" "$TREE/out/MHForever-$V-linux-x64.tar.gz.sha256" "$OUT/"
rm -rf "$TREE/out"
echo LINUX_BUILD_DONE
