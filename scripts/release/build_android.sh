#!/bin/bash
# The Android half of `release.py build` that needs Linux (WSL): the release commit's sources into $TREE/src, every
# program in one build folder, and what the app is made of (platforms/android/stage.py) as $OUT/android-stage.tar, which
# release.py then builds and signs with Gradle on Windows.
# Usage: build_android.sh <android.env written by release.py>
set -euo pipefail
source "$1"
export ANDROID_NDK_HOME=$NDK

echo "== sources"
mkdir -p "$TREE/src"
rm -rf "$TREE/src.new" && mkdir -p "$TREE/src.new" && tar xf "$SRC_TAR" -C "$TREE/src.new"
# No -t: files that did not change keep their times, so only what changed is rebuilt.
rsync -rlp --checksum --delete --exclude user_data --exclude launcher/ui/dist --exclude /build "$TREE/src.new/" "$TREE/src/"
rm -rf "$TREE/src.new"
mkdir -p "$TREE/src/launcher/ui/dist" # the UI is built on Windows (npm)
cp "$WT/launcher/ui/dist/index.html" "$TREE/src/launcher/ui/dist/index.html"

echo "== generated code"
mkdir -p "$TREE/generated_all"
rsync -r --checksum --delete "$WT/user_data/generated/" "$TREE/generated_all/"

build=$TREE/release-$ABI-all
echo "== $build"
(cd "$TREE/src" && nice -n 19 cmake --preset "android-$ABI" -B "$build" -DMHF_BUILD_TESTS=OFF \
  "-DMHF_GENERATED_DIR=$TREE/generated_all") > "$build.cfg.log" 2>&1 || { tail "$build.cfg.log"; exit 1; }
nice -n 19 cmake --build "$build" > "$build.build.log" 2>&1 || { grep -E "error|FAILED" "$build.build.log" | head; exit 1; }
tail -1 "$build.build.log"
stage=(--build "$build")
free_mb=$(df -m --output=avail /mnt/c | tail -1 | tr -d ' ')
[ "$free_mb" -gt "$MIN_FREE_MB" ] || { echo "STOPPED: C: is almost full (the WSL disk grows into it)"; exit 1; }

echo "== stage"
if [ -n "$CODE_3DS" ]; then # the 3DS games' recompiled code (docs/19-android.md, section 3)
  stage+=(--code "arm64-v8a=$CODE_3DS" --patch-tool "$PATCH_TOOL")
fi
[ -z "${CODE_WIIU:-}" ] || stage+=(--code "arm64-v8a=$CODE_WIIU") # and the Wii U games'
python3 "$TREE/src/platforms/android/stage.py" "${stage[@]}" --ui "$TREE/src/launcher/ui/dist/index.html" --out "$TREE/stage"
tar cf "$OUT/android-stage.tar" -C "$TREE/stage" .
echo ANDROID_BUILD_DONE
