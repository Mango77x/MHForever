#!/usr/bin/env bash
# The macOS application of a release, as a player unpacks it: its signature, its version, and every program starts
# (docs/33-macos-release.md). No game is opened: the runner has none.
#
#   scripts/release/smoke_macos.sh <MHForever-<version>-macos-arm64.zip>
set -euo pipefail
ARCHIVE=$1
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
export HOME=$W/home MHF_DATA_DIR=$W/data MHF_SAVES_DIR=$W/saves
mkdir -p "$HOME"
ditto -x -k "$ARCHIVE" "$W/new"
A=$W/new/MHForever.app/Contents
codesign --verify --deep --strict "$W/new/MHForever.app"
V=$(basename "$ARCHIVE" | sed -E 's/MHForever-([0-9.]+)-macos-arm64.zip/\1/')
[ "$("$A/MacOS/MHForever-cli" --version)" = "MHForever $V" ] || { echo "FAIL: the CLI is not $V"; exit 1; }
n=0
for p in "$A"/MacOS/*; do
  case $(basename "$p") in MHForever | MHForever-cli) continue ;; esac
  # Without a game it says how it is used and ends; one the system refuses, or that misses a library, is killed in silence.
  code=0
  said=$("$p" 2>&1 < /dev/null) || code=$?
  [ $code -le 2 ] && [ -n "$said" ] || { echo "FAIL: $(basename "$p") did not start (exit $code) $said"; exit 1; }
  n=$((n + 1))
done
echo "MHForever $V: signature valid, $n programs start"
# Each 3DS game's code loads.
for library in "$A"/Frameworks/*.dylib; do
  [ -f "$library" ] || continue
  python3 -c "import ctypes, sys; ctypes.CDLL(sys.argv[1]).recomp_entries" "$library"
  echo "$(basename "$library") loads"
done
# The launcher's own updater installs it over an older copy of itself.
mkdir "$W/old"
ditto "$W/new/MHForever.app" "$W/old/MHForever.app"
cat > "$W/latest.json" << EOF
{"tag_name":"v99.0.0","html_url":"https://github.com/Mango77x/MHForever/releases/tag/v99.0.0","assets":[{"name":"MHForever-99.0.0-macos-arm64.zip",
"size":$(stat -f %z "$ARCHIVE"),"digest":"sha256:$(shasum -a 256 "$ARCHIVE" | cut -d' ' -f1)","browser_download_url":"file://$ARCHIVE"}]}
EOF
MHF_UPDATE_URL="file://$W/latest.json" "$W/old/MHForever.app/Contents/MacOS/MHForever-cli" --update > "$W/update.log" 2>&1 || true
grep -q "99.0.0 is installed" "$W/update.log" || { echo "FAIL: the updater did not install it"; tail -3 "$W/update.log"; exit 1; }
codesign --verify --deep --strict "$W/old/MHForever.app"
echo "the updater installs it"
echo MACOS_SMOKE_DONE
