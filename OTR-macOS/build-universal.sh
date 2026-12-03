#!/usr/bin/env bash
# Build the RELEASE plugin set as universal binaries (Intel + Apple Silicon).
#
#     bash build-universal.sh
#     OTR_BUILD_DIR=build-universal bash build-installer.sh   # then package
#
# WHY THIS EXISTS. build-au.sh builds for the host CPU only, on purpose (see its
# comments). The first shipped .pkg was built that way on the Intel Mac, so every
# bundle in it was x86_64 only -- and on an M-series Mac the installer would not
# even open without Rosetta. This script is the "build each arch separately and
# lipo them" step those comments describe:
#
#   build-cmake-x86_64/   -DCMAKE_OSX_ARCHITECTURES=x86_64  (AVX2 + FMA, as measured)
#   build-cmake-arm64/    -DCMAKE_OSX_ARCHITECTURES=arm64   (NEON via the vectoriser)
#   build-universal/assets/   every Mach-O joined with lipo, skin added, signed
#
# A single "-arch x86_64 -arch arm64" build cannot do this: it compiles every
# source with one set of flags, CMakeLists.txt then drops -mavx2, and the Intel
# slice gets slower than every documented figure.
#
# RUN IT ON THE APPLE SILICON MAC. clap-wrapper's AU build helper is compiled for
# the TARGET arch and then EXECUTED during the build (it dlopens the freshly
# built CLAP to generate the AU's Info.plist). An Intel Mac cannot execute the
# arm64 helper, so the arm64 AU cannot be built there. An M-series Mac runs the
# x86_64 helper under Rosetta, so it can build both. Rosetta, once:
#     softwareupdate --install-rosetta --agree-to-license
#
# SIGNING. Ad-hoc ("-") by default, which is the minimum arm64 needs to load a
# binary at all, and which re-seals the bundles after the skin is copied in.
# For a public release set a Developer ID; hardened runtime and a secure
# timestamp are then added, which notarisation requires:
#     OTR_SIGN_ID="Developer ID Application: <name> (<TEAMID>)" bash build-universal.sh
set -eu

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/src/WaveLab.0.2"
SDKS="$HERE/sdkbundle"
OUT="$HERE/build-universal"
ARCHS=(x86_64 arm64)
SIGN_ID="${OTR_SIGN_ID:--}"
# OTR_AAX_SDK=/path/to/aax-sdk also builds the AAX (.aaxplugin) for Pro Tools.
# Avid's SDK is not in the repository -- see CMakeLists.txt -- so without it
# the other formats build exactly as before.
AAX_SDK="${OTR_AAX_SDK:-}"

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

[ "$(uname -s)" = "Darwin" ] || fail "this script is for macOS"
xcode-select -p >/dev/null 2>&1 || fail "run: xcode-select --install"
command -v cmake >/dev/null 2>&1 || fail "CMake not found -- brew install cmake"
[ -f "$SRC/CMakeLists.txt" ] || fail "missing $SRC/CMakeLists.txt"

# ---- can this machine build both? ---------------------------------------
# `uname -m` lies inside a Rosetta shell (says x86_64 on an M Mac), so ask the
# kernel whether the hardware is arm64.
say "== environment =="
if [ "$(sysctl -n hw.optional.arm64 2>/dev/null || echo 0)" = 1 ]; then
    echo "  host       Apple Silicon"
    arch -x86_64 /usr/bin/true 2>/dev/null || fail "Rosetta is not installed, and the \
x86_64 AU build helper needs it. Run:
    softwareupdate --install-rosetta --agree-to-license"
    echo "  rosetta    present"
else
    fail "this is an Intel Mac. It cannot run the arm64 AU build helper, so the arm64
       Audio Unit cannot be built here. Copy this folder to the Apple Silicon Mac
       and run build-universal.sh there; it builds the Intel half too."
fi
echo "  macOS      $(sw_vers -productVersion)"
echo "  cmake      $(cmake --version | head -1 | awk '{print $3}')"
echo "  signing    $([ "$SIGN_ID" = - ] && echo 'ad-hoc (local testing only)' || echo "$SIGN_ID")"
if [ -n "$AAX_SDK" ]; then
    [ -f "$AAX_SDK/cmake/AAX_SDKFunctions.cmake" ] || fail "OTR_AAX_SDK=$AAX_SDK is not an AAX SDK"
    echo "  AAX        $AAX_SDK"
else
    echo "  AAX        no (set OTR_AAX_SDK to build it)"
fi
AAXARG=()
[ -n "$AAX_SDK" ] && AAXARG=(-DWAVELAB_AAX_SDK="$AAX_SDK")

# ---- SDKs ------------------------------------------------------------------
# Same rule as build-au.sh: re-unpack if the tarball is newer than the bundle.
if [ -f "$SDKS/VERSIONS.txt" ] && [ "$HERE/sdks.tar.gz" -nt "$SDKS/VERSIONS.txt" ]; then
    rm -rf "$SDKS"
fi
if [ ! -d "$SDKS" ]; then
    [ -f "$HERE/sdks.tar.gz" ] || fail "no sdks.tar.gz and no sdkbundle/"
    say "== unpacking SDKs =="
    tar -xzf "$HERE/sdks.tar.gz" -C "$HERE" || fail "could not unpack sdks.tar.gz"
fi
# clap-wrapper's AU build helper maps aufx/aumu/aumi to its wrapper types and
# sends anything else -- aumf, which CMakeLists.txt uses -- to the INSTRUMENT
# wrapper, with only a warning in the build log. Treat aumf as the effect it is.
# Idempotent; perl rather than sed -i because BSD and GNU sed disagree on -i.
HELPER="$SDKS/clap-wrapper/src/detail/auv2/build-helper/build-helper.cpp"
grep -q 'u.type == "aumf"' "$HELPER" \
    || perl -pi -e 's/else if \(u\.type == "aufx"\)/else if (u.type == "aufx" || u.type == "aumf")/' "$HELPER" \
    || fail "could not patch clap-wrapper's AU build helper"
grep -q 'u.type == "aumf"' "$HELPER" || fail "clap-wrapper's AU build helper was not patched for aumf"


# ---- one complete build per architecture ---------------------------------
JOBS="$(sysctl -n hw.ncpu)"
for a in "${ARCHS[@]}"; do
    say "== $a =="

    # Static cairo, one prefix per arch: a .a holds one architecture and the
    # linker refuses the wrong one. The existing cairo-static/ was built on the
    # Intel Mac, so it is NOT reused -- an arch mismatch there would only show
    # up as a link error half way through the build.
    CAIRO="$HERE/cairo-static-$a"
    GUIARG=()
    if [ -f "$CAIRO/lib/libcairo.a" ] && lipo -archs "$CAIRO/lib/libcairo.a" | grep -qw "$a"; then
        echo "  cairo      $CAIRO (already built)"
        GUIARG=(-DWAVELAB_CAIRO_STATIC="$CAIRO")
    elif [ -d "$HERE/cairosrc" ]; then
        echo "  cairo      building for $a (a few minutes, once)"
        rm -rf "$CAIRO"
        OTR_ARCH="$a" ARCHFLAGS="-arch $a" \
            bash "$HERE/build-cairo-static.sh" "$HERE/cairosrc" "$CAIRO" \
            || fail "static cairo failed for $a -- a release without its GUI is not one to ship"
        GUIARG=(-DWAVELAB_CAIRO_STATIC="$CAIRO")
    else
        fail "no cairosrc/ -- cannot build the GUI for $a"
    fi

    B="$HERE/build-cmake-$a"
    # 10.15 for the reasons in build-au.sh; the arm64 slice is 11.0 regardless.
    cmake -B "$B" -S "$SRC" \
          -DCMAKE_BUILD_TYPE=Release \
          -DCMAKE_OSX_ARCHITECTURES="$a" \
          -DCMAKE_OSX_DEPLOYMENT_TARGET=10.15 \
          -DWAVELAB_SDK_DIR="$SDKS" \
          -DLV2_INCLUDE_DIR="$HERE/include" \
          "${GUIARG[@]}" ${AAXARG[@]+"${AAXARG[@]}"} >"$B.configure.log" 2>&1 \
        || { tail -30 "$B.configure.log"; fail "configure failed for $a (full log: $B.configure.log)"; }
    grep -E "WaveLab:" "$B.configure.log" | sed 's/^-- /  /'
    cmake --build "$B" -j"$JOBS" || fail "build failed for $a"
done

# ---- join them --------------------------------------------------------------
say "== lipo =="
X86="$HERE/build-cmake-x86_64/assets"
ARM="$HERE/build-cmake-arm64/assets"
rm -rf "$OUT"; mkdir -p "$OUT"
cp -R "$ARM" "$OUT/assets"

shopt -s nullglob
for b in "$OUT/assets/"*.component "$OUT/assets/"*.vst3 \
         "$OUT/assets/"*.clap "$OUT/assets/"*.app "$OUT/assets/"*.aaxplugin; do
    name="$(basename "$b")"
    [ -d "$X86/$name" ] || fail "$name was built for arm64 but not for x86_64"
    # Every Mach-O in the bundle, not just Contents/MacOS: if a format ever
    # gains a helper or a framework, it must not slip through as arm64-only.
    while IFS= read -r -d '' f; do
        lipo -archs "$f" >/dev/null 2>&1 || continue      # not Mach-O
        rel="${f#"$b"/}"
        [ -f "$X86/$name/$rel" ] || fail "$name/$rel has no x86_64 counterpart"
        lipo -create "$X86/$name/$rel" "$f" -output "$f.fat"
        mv -f "$f.fat" "$f"
        echo "  $name/$rel: $(lipo -archs "$f")"
    done < <(find "$b" -type f -perm -u+x -print0)
done

# ---- skin -----------------------------------------------------------------
# As in build-au.sh: Contents/Resources, so codesign can seal it.
say "== skin =="
# ONLY the files wavelab_gui.c's SKIN_FILE[] names, read from the source so
# the list cannot drift. skin/ is also the artwork's working folder -- SVG
# masters, @2x renders, references, _superseded/ -- 114 MB of it, which
# copied wholesale into four bundles made a 370 MB installer for 8.5 MB of
# images the panel actually loads.
if [ -d "$SRC/skin" ]; then
    SKINS=()
    while IFS= read -r f; do SKINS+=("$f"); done \
        < <(grep -oE '"skin/[^"]+"' "$SRC/wavelab_gui.c" | tr -d '"' | sort -u)
    [ "${#SKINS[@]}" -gt 0 ] || fail "no skin/ paths found in wavelab_gui.c"
    for f in "${SKINS[@]}"; do
        [ -f "$SRC/$f" ] || fail "wavelab_gui.c loads $f but it is not in $SRC"
    done
    for b in "$OUT/assets/"*.component "$OUT/assets/"*.vst3 \
             "$OUT/assets/"*.clap "$OUT/assets/"*.app "$OUT/assets/"*.aaxplugin; do
        mkdir -p "$b/Contents/Resources/skin"
        for f in "${SKINS[@]}"; do cp "$SRC/$f" "$b/Contents/Resources/skin/"; done
    done
    echo "  ${#SKINS[@]} files ($(cd "$SRC" && du -ck "${SKINS[@]}" | tail -1 | cut -f1) KB) into every bundle"
else
    echo "  no $SRC/skin -- the panel will draw its fallback tolex"
fi

# ---- sign ------------------------------------------------------------------
# LAST, after lipo and the skin: either one changes the bundle and breaks any
# earlier seal, and an arm64 binary with a broken signature is killed on load.
say "== codesign =="
SIGNARGS=(--force --sign "$SIGN_ID")
[ "$SIGN_ID" != - ] && SIGNARGS+=(--options runtime --timestamp)
for b in "$OUT/assets/"*.component "$OUT/assets/"*.vst3 \
         "$OUT/assets/"*.clap "$OUT/assets/"*.app "$OUT/assets/"*.aaxplugin; do
    codesign "${SIGNARGS[@]}" "$b" || fail "codesign failed for $(basename "$b")"
    codesign --verify --strict "$b" || fail "signature does not verify: $(basename "$b")"
    echo "  $(basename "$b")"
done

# ---- the check that would have caught the first .pkg ------------------------
say "== verify: every binary must be x86_64 + arm64 =="
bad=0
while IFS= read -r -d '' f; do
    archs="$(lipo -archs "$f" 2>/dev/null)" || continue
    # Each name tested on its own. A single pattern like *" x86_64 "*" arm64 "*
    # needs TWO spaces between them, and lipo prints one -- so it rejected
    # every correct binary on its first run.
    case " $archs " in *" x86_64 "*) ;; *) bad=1; echo "  NO x86_64: ${f#"$OUT/assets/"} ($archs)" ;; esac
    case " $archs " in *" arm64 "*)  ;; *) bad=1; echo "  NO arm64:  ${f#"$OUT/assets/"} ($archs)" ;; esac
done < <(find "$OUT/assets" -type f -perm -u+x -print0)
[ "$bad" = 0 ] || fail "some binaries are not universal -- do not package this"
echo "  all universal"

cat <<EOF

  Universal bundles are in  $OUT/assets

  NEXT
    1. Package them:
           OTR_BUILD_DIR="$OUT" bash build-installer.sh
    2. On this Mac:  auval -v aumf Wlb1 Sldv   (after installing)
    3. On the Intel Mac, install the same .pkg and run auval there too.
       To test the Intel slice HERE:  arch -x86_64 auval -v aumf Wlb1 Sldv
EOF
