#!/usr/bin/env bash
# Build the Audio Unit (and CLAP, and VST3) on macOS via CMake + clap-wrapper.
#
#   COPY THIS FOLDER OFF THE STICK FIRST. It is FAT32, which carries no
#   executable bit and no symlinks, and CMake wants somewhere normal to work.
#
#     cp -R /Volumes/OTR_TEST/OTR-macOS ~/Desktop/
#     cd ~/Desktop/OTR-macOS
#     bash build-au.sh
#
# This is the step that has never been run: AUv2 is only added to the format
# list when CMake is on APPLE, so it has never been compiled anywhere. The
# CLAP and VST3 halves are verified on Linux (0-sample null against the LV2
# build); the AU is the unknown.
#
# NO NETWORK NEEDED. The CLAP, VST3 and AudioUnit SDKs travel on the stick as
# sdks.tar.gz (16 MB) and this script unpacks them next to itself. That is why
# they are an archive rather than a folder: 30 MB of small files takes minutes
# to write to FAT32, one archive takes half a second.
#
# The deployment target is set to 10.15 for two reasons: below it, C++17's
# std::filesystem is missing and clap-wrapper DOWNLOADS a stub library for it,
# which quietly breaks the offline build; and 10.15 is a sane floor for a
# plugin shipping today (the arm64 slice is 11.0 regardless).
#
# Needs: Xcode command line tools and CMake >= 3.21.
set -eu

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/src/WaveLab.0.1"
BUILD="$HERE/build-cmake"

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

[ "$(uname -s)" = "Darwin" ] || fail "this script is for macOS"
xcode-select -p >/dev/null 2>&1 || fail "run: xcode-select --install"
command -v cmake >/dev/null 2>&1 || fail "CMake not found -- brew install cmake"
[ -f "$SRC/CMakeLists.txt" ] || fail "missing $SRC/CMakeLists.txt"

# ---- unpack the SDKs that travelled with us -------------------------
SDKS="$HERE/sdkbundle"
# Re-unpack whenever the tarball is newer than what was unpacked. The first
# two bundles were each wrong in a different way -- one missing the LV2
# headers, one carrying AudioUnitSDK main instead of the pinned 1.1.0 -- and
# both times an already-extracted sdkbundle/ meant the fix silently did not
# arrive. Comparing timestamps against VERSIONS.txt catches every such case
# instead of testing for one symptom at a time.
if [ -f "$SDKS/VERSIONS.txt" ] && [ "$HERE/sdks.tar.gz" -nt "$SDKS/VERSIONS.txt" ]; then
    say "== a newer sdks.tar.gz arrived; replacing sdkbundle =="
    rm -rf "$SDKS"
elif [ -d "$SDKS" ] && [ ! -f "$SDKS/VERSIONS.txt" ]; then
    say "== sdkbundle predates VERSIONS.txt; replacing =="
    rm -rf "$SDKS"
fi
if [ ! -d "$SDKS" ]; then
    [ -f "$HERE/sdks.tar.gz" ] || fail "no sdks.tar.gz and no sdkbundle/ -- \
the SDKs did not come across; re-copy the folder from the stick"
    say "== unpacking SDKs (once) =="
    tar -xzf "$HERE/sdks.tar.gz" -C "$HERE" || fail "could not unpack sdks.tar.gz"
fi
for s in clap clap-wrapper vst3sdk AudioUnitSDK; do
    [ -d "$SDKS/$s" ] || fail "missing $SDKS/$s after unpacking"
done
echo "  SDKs       $SDKS (offline)"

# clap-wrapper's AU build helper maps aufx/aumu/aumi to its wrapper types and
# sends anything else -- aumf, which CMakeLists.txt uses -- to the INSTRUMENT
# wrapper, with only a warning in the build log. Treat aumf as the effect it is.
# Idempotent; perl rather than sed -i because BSD and GNU sed disagree on -i.
HELPER="$SDKS/clap-wrapper/src/detail/auv2/build-helper/build-helper.cpp"
grep -q 'u.type == "aumf"' "$HELPER" \
    || perl -pi -e 's/else if \(u\.type == "aufx"\)/else if (u.type == "aufx" || u.type == "aumf")/' "$HELPER" \
    || fail "could not patch clap-wrapper's AU build helper"
grep -q 'u.type == "aumf"' "$HELPER" || fail "clap-wrapper's AU build helper was not patched for aumf"

ARCH="$(uname -m)"
say "== environment =="
echo "  macOS      $(sw_vers -productVersion)  ($ARCH)"
echo "  cmake      $(cmake --version | head -1 | awk '{print $3}')"
echo "  toolchain  $(cc --version | head -1)"

# Host architecture only, deliberately. A universal build has to compile every
# source once per arch with ONE set of flags, and -mavx2 does not exist on
# arm64 -- CMakeLists.txt warns and drops SIMD entirely if you ask for both,
# which makes the x86_64 slice slower than every measurement in doc/. For a
# release, build each arch separately and join them:
#
#   cmake -B build-x86 -DCMAKE_OSX_ARCHITECTURES=x86_64 && cmake --build build-x86
#   cmake -B build-arm -DCMAKE_OSX_ARCHITECTURES=arm64  && cmake --build build-arm
#   lipo -create <each>/assets/.../MacOS/<binary> -output <universal binary>
#
# For today the question is only "does the AU build and load", so: host arch.
# The GUI needs static cairo, which macOS does not ship. Built once, reused.
CAIRO="$HERE/cairo-static"
GUIARG=()
if [ -f "$CAIRO/lib/libcairo.a" ]; then
    echo "  cairo      $CAIRO (static, already built)"
    GUIARG=(-DWAVELAB_CAIRO_STATIC="$CAIRO")
elif [ -d "$HERE/cairosrc" ]; then
    say "== building static cairo (once, a few minutes) =="
    bash "$HERE/build-cairo-static.sh" "$HERE/cairosrc" "$CAIRO" \
        && GUIARG=(-DWAVELAB_CAIRO_STATIC="$CAIRO") \
        || echo "  cairo build FAILED -- continuing without a GUI"
else
    echo "  no cairosrc/ -- building without a GUI (host generic panel)"
fi

say "== configure (offline: no downloads) =="
cmake -B "$BUILD" -S "$SRC" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=10.15 \
      -DWAVELAB_SDK_DIR="$SDKS" \
      -DLV2_INCLUDE_DIR="$HERE/include" \
      ${GUIARG[@]+"${GUIARG[@]}"} \
    || fail "configure failed -- send me the output above"

say "== build =="
cmake --build "$BUILD" -j"$(sysctl -n hw.ncpu)" \
    || fail "build failed -- send me the output above"

say "== what came out =="
find "$BUILD/assets" -maxdepth 1 -mindepth 1 | sed 's|^|  |'

# ---- the photographic skin ------------------------------------------
# 6 MB of PNG that the panel loads at instantiate. Without it the GUI still
# comes up and every control works -- skin_load() treats each file as optional
# and the panel falls back to drawn tolex -- so a missing skin is not an error
# here, just an amp that looks wrong.
#
# Contents/Resources, not the bundle root. otr_entry_init() steps down into it
# on macOS precisely because loose files beside Contents/ cannot be sealed by
# codesign, which matters the moment this is notarised for distribution.
say "== skin =="
if [ -d "$SRC/skin" ]; then
    n=0
    for b in "$BUILD/assets/"*.component "$BUILD/assets/"*.vst3 \
             "$BUILD/assets/"*.clap "$BUILD/assets/"*.app; do
        [ -d "$b/Contents" ] || continue
        mkdir -p "$b/Contents/Resources/skin"
        # Only what wavelab_gui.c's SKIN_FILE[] loads: skin/ also holds the
        # artwork's working files (114 MB of SVG masters, @2x renders and
        # references). See build-universal.sh.
        grep -oE '"skin/[^"]+"' "$SRC/wavelab_gui.c" | tr -d '"' | sort -u |
        while IFS= read -r f; do
            cp "$SRC/$f" "$b/Contents/Resources/skin/" || fail "skin copy failed: $f"
        done
        n=$((n + 1))
    done
    echo "  $(grep -oE '"skin/[^"]+"' "$SRC/wavelab_gui.c" | sort -u | wc -l | tr -d ' ') files into $n bundle(s)"
else
    echo "  no $SRC/skin -- the panel will draw its fallback tolex"
fi

# The AU has to be installed where macOS looks, then registered, before any
# host will see it. This is the step people miss.
AUDIR="$HOME/Library/Audio/Plug-Ins/Components"
VSTDIR="$HOME/Library/Audio/Plug-Ins/VST3"
CLAPDIR="$HOME/Library/Audio/Plug-Ins/CLAP"
mkdir -p "$AUDIR" "$VSTDIR" "$CLAPDIR"

shopt -s nullglob
for c in "$BUILD/assets/"*.component; do
    rm -rf "$AUDIR/$(basename "$c")"; cp -R "$c" "$AUDIR/"; echo "  installed $(basename "$c")"
done
for v in "$BUILD/assets/"*.vst3; do
    rm -rf "$VSTDIR/$(basename "$v")"; cp -R "$v" "$VSTDIR/"; echo "  installed $(basename "$v")"
done
for k in "$BUILD/assets/"*.clap; do
    rm -rf "$CLAPDIR/$(basename "$k")"; cp -R "$k" "$CLAPDIR/"; echo "  installed $(basename "$k")"
done

# ---- the standalone --------------------------------------------------
# Into ~/Applications rather than /Applications: no sudo, and it is the
# per-user location Finder already shows alongside the system one.
APPDIR="$HOME/Applications"
for a in "$BUILD/assets/"*.app; do
    mkdir -p "$APPDIR"
    rm -rf "$APPDIR/$(basename "$a")"
    cp -R "$a" "$APPDIR/"
    echo "  installed $(basename "$a") -> $APPDIR"
done

say "== validate the Audio Unit =="
# auval is Apple's own AU test harness and is the real gate: if auval fails,
# Logic and GarageBand will not load the plugin no matter what REAPER does.
# aufx/Wlb1/Sldv are the type, subtype and manufacturer set in CMakeLists.txt.
killall -9 AudioComponentRegistrar 2>/dev/null || true
sleep 1
auval -a | grep -i "Wlb1\|Wave Lab" || echo "  (not listed yet -- see notes below)"
echo
echo "  full validation:"
echo "      auval -v aufx Wlb1 Sldv"

cat <<EOF

  NEXT
    1. auval -v aufx Wlb1 Sldv     <- must pass before Logic will touch it
    2. Quit REAPER completely, reopen, rescan. The CLAP, the VST3 and the AU
       should all appear, and all three must sound identical -- they are the
       same object code.
    3. If Gatekeeper blocks anything:
           xattr -dr com.apple.quarantine "$AUDIR" "$VSTDIR" "$CLAPDIR"

  IF auval DOES NOT LIST IT
    macOS caches the component registry aggressively. Log out and back in, or
    reboot, then rerun auval -a. A brand-new AU frequently needs that once.

  WHAT TO SEND BACK
    the auval -v output, and whether all three formats sound the same.
EOF
