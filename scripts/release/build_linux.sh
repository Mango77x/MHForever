#!/bin/bash
# The Linux half of `release.py build`, run in WSL: the release commit's sources into $TREE/src, the generated code and
# the launcher's UI from the Windows checkout, every program in one build folder, then the archive into $OUT.
# Usage: build_linux.sh <linux.env written by release.py>
set -euo pipefail
source "$1"
LAUNCHER=$BUILD/launcher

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
mkdir -p "$TREE/generated_all"
rsync -r --checksum --delete "$WT/user_data/generated/" "$TREE/generated_all/"

echo "== $BUILD"
# shellcheck disable=SC2086
nice -n 19 cmake -G Ninja -S "$TREE/src" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DMHF_BUILD_TESTS=OFF "-DMHF_GENERATED_DIR=$TREE/generated_all" $CMAKE_OPTIONS > "$BUILD.cfg.log" 2>&1 || { tail "$BUILD.cfg.log"; exit 1; }
nice -n 19 cmake --build "$BUILD" > "$BUILD.build.log" 2>&1 || { grep -E "error|FAILED" "$BUILD.build.log" | head; exit 1; }
tail -1 "$BUILD.build.log"
free_mb=$(df -m --output=avail /mnt/c | tail -1 | tr -d ' ')
echo "free on C: ${free_mb} MB"
[ "$free_mb" -gt "$MIN_FREE_MB" ] || { echo "STOPPED: C: is almost full (the WSL disk grows into it)"; exit 1; }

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
