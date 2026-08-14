#!/bin/bash
# Build On The Road 3 and Wave Lab 0.1 as macOS LV2 plugins.
#
# Run this ON THE MAC, from the USB drive or from a copy of it:
#
#     ./build-macos.sh
#
# Needs the Xcode command line tools and nothing else -- the LV2 headers
# travel with this folder, so there is no Homebrew step.  Nothing outside
# ~/Library/Audio/Plug-Ins/LV2 is written.
#
# The GUI is deliberately not built.  It is a raw Xlib/cairo X11UI, which
# only REAPER-on-Linux embeds; REAPER on macOS will show its own generic
# parameter panel instead.  Every control is still there and still
# automatable -- the knobs just look like sliders.  For a CPU/stability
# test that is an advantage, not a loss: it takes the GUI out of the
# measurement entirely.

set -eu

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/src"
INC="$HERE/include"
OUT="$HERE/build"
LV2DIR="$HOME/Library/Audio/Plug-Ins/LV2"

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

# ---------------------------------------------------------------- checks

say "== environment =="

[ "$(uname -s)" = "Darwin" ] || fail "this script is for macOS; on Linux use each tree's own Makefile"

ARCH="$(uname -m)"
echo "  macOS      $(sw_vers -productVersion)  ($ARCH)"

if ! xcode-select -p >/dev/null 2>&1; then
    fail "Xcode command line tools missing.  Run:  xcode-select --install"
fi
echo "  toolchain  $(cc --version | head -1)"

# The DSP is compiled with AVX2 + FMA, as on Linux.  Every Intel Mac from
# 2015 on has both; the check exists so a failure says WHY rather than
# dying with SIGILL the first time the amp runs.
SIMD="-mavx2 -mfma"
if [ "$ARCH" = "x86_64" ]; then
    FEAT="$(sysctl -n machdep.cpu.leaf7_features 2>/dev/null || true)"
    if echo "$FEAT" | grep -qw AVX2; then
        echo "  simd       AVX2 + FMA"
    else
        SIMD="-msse4.2"
        echo "  simd       no AVX2 on this CPU -- falling back to SSE4.2 (slower;"
        echo "             a CPU-load comparison against the Linux box is then"
        echo "             not apples to apples)"
    fi
elif [ "$ARCH" = "arm64" ]; then
    # Apple Silicon.  The C is portable, but -mavx2 is meaningless and the
    # offline harness reads the x86 cycle counter, so it is skipped below.
    SIMD=""
    echo "  simd       Apple Silicon -- NEON via the compiler's own vectoriser"
    echo "             (this is not the same code the Linux box runs; a CPU"
    echo "             number from here does not compare directly)"
else
    fail "unexpected architecture: $ARCH"
fi

mkdir -p "$OUT" "$LV2DIR"

# ------------------------------------------------------------------ build

# $1 source dir  $2 basename  $3 bundle name
build_one() {
    local dir="$SRC/$1" base="$2" bundle="$3"
    local dylib="$OUT/$base.dylib"

    say "== $bundle =="

    [ -f "$dir/wavelab.c" ] || fail "missing $dir/wavelab.c"

    echo "  compiling $base.dylib"
    cc -O3 -fPIC -Wall -Wextra $SIMD \
       -I "$INC" \
       -dynamiclib "$dir/wavelab.c" -o "$dylib" -lm \
        || fail "compile failed for $base -- see the messages above"

    # The offline harness: the same .dylib, no host, no GUI, no audio
    # device, with a per-block cycle histogram.  This is the instrument
    # that separates "the plugin is too slow" from "the machine's audio
    # stack is mistuned", because it has no audio stack in it.
    if [ "$ARCH" = "x86_64" ]; then
        echo "  compiling otr-offline-$base"
        cc -O3 -Wall -Wextra $SIMD -I "$INC" -I "$dir" \
           "$dir/otr-offline.c" -o "$OUT/otr-offline-$base" -lm \
            || fail "compile failed for otr-offline ($base)"
    else
        echo "  skipping otr-offline (needs the x86 cycle counter)"
    fi

    # Install by rename, never by cp over the target.  cp truncates and
    # rewrites in place, reusing the inode, so a host that already has the
    # library mapped keeps that mapping while the bytes change underneath
    # it.  That corrupted a running REAPER repeatedly on Linux.  mv within
    # one filesystem is atomic and creates a new inode.
    local dest="$LV2DIR/$bundle"
    mkdir -p "$dest"
    install_atomic "$dylib"                    "$dest/$base.dylib"
    install_atomic "$dir/$base.macos.ttl"      "$dest/$base.ttl"
    install_atomic "$dir/manifest.macos.ttl"   "$dest/manifest.ttl"
    echo "  installed  $dest"
}

install_atomic() {
    local src="$1" dst="$2" tmp
    tmp="$(dirname "$dst")/.$(basename "$dst").new"
    cp "$src" "$tmp"
    mv -f "$tmp" "$dst"
}

build_one OnTheRoad.3 OnTheRoad_v3 OnTheRoad_v3.lv2
build_one WaveLab.0.1 WaveLab_v1  OnTheRoadWaveLab_v1.lv2

# ------------------------------------------------------------------ done

say "== done =="
cat <<EOF

  Installed into  $LV2DIR

    OnTheRoad_v3.lv2     "On The Road 3"            (tabulated build)
    OnTheRoadWaveLab_v1.lv2  "On The Road Wave Lab 0.1" (full nodal DK build)

  In REAPER:  quit it completely first, then reopen and
              Options > Preferences > Plug-ins > VST > "Re-scan"
              (LV2 is scanned alongside VST; there is no separate button).
              Both appear under the LV2 heading in the FX browser.

  If REAPER does not see them, point it explicitly:

      export LV2_PATH="\$HOME/Library/Audio/Plug-Ins/LV2"
      open -a REAPER

  Host-free CPU measurement (this is the real test):

      $OUT/otr-offline-OnTheRoad_v3 test/di-test.wav /dev/null --block 256
      $OUT/otr-offline-WaveLab_v1   test/di-test.wav /dev/null --block 256

  See README-macOS.md for what the numbers mean and what to send back.
EOF
