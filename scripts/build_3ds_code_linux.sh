#!/bin/bash
# Builds a 3DS title's code library for Linux (<title id>.so) from the C that 3dsrecomp generated for it, on Windows or
# on Linux (the generated C is the same for both: docs/15-mh4u-plan.md, M1):
#
#   scripts/build_3ds_code_linux.sh <folder with the generated .c and .h files> <title id> [<jobs>]
#
# It copies the sources to a folder of its own (~/3ds-code/<title id>, native files compile far faster than through
# /mnt/c in WSL), compiles them with 3dsrecomp's own flags (src/compile.rs at the pinned commit: FLAGS and UNIX_FLAGS),
# largest first, skipping objects that are newer than their source, and links <title id>.so there. CC picks the compiler
# (clang by default) and LDFLAGS adds to the link (for Android: docs/19-android.md, section 3). Each compiler takes a few
# GB at its peak for the largest files: keep <jobs> (default 8) below the memory in GB divided by two. 4 Ultimate: 590
# files, about 50 minutes on 8 jobs, a 344 MB library.
set -euo pipefail
if [ $# -lt 2 ]; then
    echo "usage: $0 <generated C folder> <title id> [<jobs>]" >&2
    exit 2
fi
SRC=$1
ID=$2
JOBS=${3:-8}
CC=${CC:-clang}
[[ $ID =~ ^[0-9A-Fa-f]{16}$ ]] || { echo "error: $ID is not a title id (0004000000126100)" >&2; exit 2; }
[ -f "$SRC/recomp.h" ] || { echo "error: $SRC has no recomp.h: not what 3dsrecomp generates" >&2; exit 2; }
D=${MHF_3DS_CODE_DIR:-$HOME/3ds-code}/$ID
mkdir -p "$D"
start=$(date +%s)
rsync -rt --include='*.c' --include='*.h' --exclude='*' "$SRC/" "$D/"
cd "$D"
echo "$(ls *.c | wc -l) C files, $(du -sh --exclude='*.o' --exclude='*.so' . | cut -f1); $($CC --version | head -1)"
export CC
ls -S *.c | xargs -P "$JOBS" -I{} sh -c '
    f={}; o=${f%.c}.o
    [ -f "$o" ] && [ "$o" -nt "$f" ] && exit 0
    nice -n 10 $CC -O2 -ffp-contract=off -fno-math-errno -w -fPIC -fvisibility=hidden -I . -c "$f" -o "$o.tmp" &&
        mv "$o.tmp" "$o" || { echo "error: $f did not compile" >&2; exit 255; }'
$CC -shared ${LDFLAGS:-} -o "$ID.so" *.o
echo "built $D/$ID.so ($(du -m "$ID.so" | cut -f1) MB) in $(( $(date +%s) - start ))s; needs: $(readelf -d "$ID.so" | grep NEEDED | tr -s ' ' | cut -d' ' -f6 | tr '\n' ' ')"
nm -D --defined-only "$ID.so" | grep -q " recomp_entries$" || { echo "error: the library exports no recomp_entries" >&2; exit 1; }
