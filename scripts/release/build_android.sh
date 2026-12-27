#!/bin/bash
# The Android half of `release.py build` that needs Linux (WSL): the release commit's sources into $TREE/src, one build
# folder per game program, and what the app is made of (platforms/android/stage.py) as $OUT/android-stage.tar, which
# release.py then builds and signs with Gradle on Windows.
# Usage: build_android.sh <android.env written by release.py>
set -euo pipefail
source "$1"
export CCACHE_DIR=$TREE/ccache CCACHE_BASEDIR=$TREE CCACHE_NOHASHDIR=1 CCACHE_MAXSIZE=5G # with ccache in release.toml
export ANDROID_NDK_HOME=$NDK

echo "== sources"
mkdir -p "$TREE/src"
rm -rf "$TREE/src.new" && mkdir -p "$TREE/src.new" && tar xf "$SRC_TAR" -C "$TREE/src.new"
# No -t: files that did not change keep their times, so only what changed is rebuilt.
rsync -rlp --checksum --delete --exclude user_data --exclude launcher/ui/dist --exclude /build "$TREE/src.new/" "$TREE/src/"
rm -rf "$TREE/src.new"
mkdir -p "$TREE/src/launcher/ui/dist" # the UI is built on Windows (npm)
cp "$WT/launcher/ui/dist/index.html" "$TREE/src/launcher/ui/dist/index.html"

launcher=ON # in the first folder, with the 3DS program; in the rest only their game is built
stage=()
for pair in "${GAMES[@]}"; do
  name=${pair%%:*}
  program=${pair##*:} # mhfu-us: the game mhfu, in lib<program>.so (two games of one name would replace each other)
  game=${program%%-*}
  build=$TREE/release-$ABI/${name//\//-}
  echo "== $name"
  mkdir -p "$TREE/generated/$name" "$build"
  rsync -r --checksum --delete "$WT/user_data/generated/$name/" "$TREE/generated/$name/"
  # shellcheck disable=SC2086
  (cd "$TREE/src" && nice -n 19 cmake --preset "android-$ABI" -B "$build" -DMHF_BUILD_TESTS=OFF -DMHF_BUILD_LAUNCHER=$launcher $CMAKE_OPTIONS \
    "-DMHF_${game^^}_GENERATED=$TREE/generated/$name" "-DMHF_${game^^}_PROGRAM_NAME=$program") > "$build.cfg.log" 2>&1 || { tail "$build.cfg.log"; exit 1; }
  target=$game
  [ "$launcher" = OFF ] || target=all
  nice -n 19 cmake --build "$build" -j8 --target "$target" > "$build.build.log" 2>&1 || { grep -E "error|FAILED" "$build.build.log" | head; exit 1; }
  tail -1 "$build.build.log"
  stage+=(--build "$build")
  launcher=OFF
  free_mb=$(df -m --output=avail /mnt/c | tail -1 | tr -d ' ')
  [ "$free_mb" -gt "$MIN_FREE_MB" ] || { echo "STOPPED: C: is almost full (the WSL disk grows into it)"; exit 1; }
done

echo "== stage"
if [ -n "$CODE_3DS" ]; then # the 3DS games' recompiled code (docs/19-android.md, section 3)
  stage+=(--code "arm64-v8a=$CODE_3DS" --patch-tool "$PATCH_TOOL")
fi
python3 "$TREE/src/platforms/android/stage.py" "${stage[@]}" --ui "$TREE/src/launcher/ui/dist/index.html" --out "$TREE/stage"
tar cf "$OUT/android-stage.tar" -C "$TREE/stage" .
echo ANDROID_BUILD_DONE
