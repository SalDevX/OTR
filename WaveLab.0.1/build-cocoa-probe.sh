#!/usr/bin/env bash
# Build and install the CocoaUI probe. Run this ON THE MAC, from a copy of the
# OTR-macOS folder on a normal disk (FAT32 carries no executable bit).
#
#   bash build-cocoa-probe.sh
#
# It answers one question and nothing else: does REAPER on macOS embed an LV2
# ui:CocoaUI? A whole Gtk3UI was once written for this plugin and REAPER
# silently ignored it -- the host does not report the failure, it just shows
# its generic panel. This costs an afternoon instead of a week.
#
# The DSP is NOT rebuilt here; run build-macos.sh first if you have not.
set -eu

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/src/WaveLab.0.1"
INC="$HERE/include"
OUT="$HERE/build"
LV2DIR="$HOME/Library/Audio/Plug-Ins/LV2"
BUNDLE="OnTheRoadWaveLab_v1.lv2"
DYLIB="WaveLab_v1_cocoa.dylib"

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

[ "$(uname -s)" = "Darwin" ] || fail "this script is for macOS"
xcode-select -p >/dev/null 2>&1 || fail "run: xcode-select --install"
[ -f "$SRC/cocoa_probe.m" ] || fail "missing $SRC/cocoa_probe.m"

mkdir -p "$OUT" "$LV2DIR/$BUNDLE"

# Universal from the start. The probe has no SIMD in it, so unlike the DSP
# there is nothing to specialise per architecture -- one command covers both,
# and it proves the toolchain can produce a fat binary before the DSP has to.
say "== building $DYLIB (x86_64 + arm64) =="
clang -O2 -Wall -Wextra -dynamiclib -ObjC \
      -arch x86_64 -arch arm64 \
      -mmacosx-version-min=10.13 \
      -I "$INC" \
      "$SRC/cocoa_probe.m" -o "$OUT/$DYLIB" \
      -framework Cocoa \
    || fail "compile failed -- see above"
lipo -info "$OUT/$DYLIB"

say "== declaring it in the bundle TTL =="
( cd "$SRC" && python3 mkmacos_ttl.py --cocoa "$DYLIB" . ) \
    || fail "mkmacos_ttl.py failed"

install_atomic() {
    local src="$1" dst="$2" tmp
    tmp="$(dirname "$dst")/.$(basename "$dst").new"
    cp "$src" "$tmp"; mv -f "$tmp" "$dst"
}
install_atomic "$OUT/$DYLIB"                 "$LV2DIR/$BUNDLE/$DYLIB"
install_atomic "$SRC/WaveLab_v1.macos.ttl"   "$LV2DIR/$BUNDLE/WaveLab_v1.ttl"
install_atomic "$SRC/manifest.macos.ttl"     "$LV2DIR/$BUNDLE/manifest.ttl"

say "== done =="
cat <<EOF
  Installed  $LV2DIR/$BUNDLE

  Quit REAPER COMPLETELY, reopen, and add "On The Road Wave Lab 0.1".

  WHAT YOU SHOULD SEE
    A dark panel, amber border, the words "CocoaUI embedded", and a green
    bar showing Drive.

  WHAT IT PROVES
    panel appears            -> REAPER embeds CocoaUI. The full port is on.
    bar tracks host changes  -> port_event works (host -> UI)
    clicking changes tone    -> write_function works (UI -> host)
    generic sliders instead  -> REAPER does NOT embed CocoaUI. Stop here and
                                tell me; no drawing code would have helped.

  If Gatekeeper blocks it (likely on an unsigned build):
      xattr -dr com.apple.quarantine "$LV2DIR/$BUNDLE"
  and for a real release you will need a Developer ID signature plus
  notarisation -- see the notes in README-macOS.md.

  To go back to the generic panel:
      cd "$SRC" && python3 mkmacos_ttl.py .   # no --cocoa
      then rerun build-macos.sh
EOF
