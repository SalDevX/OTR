#!/usr/bin/env bash
# Build the shipping macOS installer: one .pkg, with a checkbox per format.
#
#   bash build-installer.sh            # after build-au.sh has produced assets
#
# Output: dist/OTR-nodal-DK-<version>.pkg
#
# WHY A .pkg. Installer.app already is the GUI the user asked for -- a
# component list with checkboxes, an admin prompt, a receipt database, and an
# uninstall trail -- and pkgbuild/productbuild ship with the Command Line
# Tools. A hand-written installer app would be a second product to maintain and
# would still have to write to the same four directories.
#
# WHAT GOES WHERE, and why system-wide rather than per-user:
#
#   Audio Unit   /Library/Audio/Plug-Ins/Components
#   VST3         /Library/Audio/Plug-Ins/VST3
#   CLAP         /Library/Audio/Plug-Ins/CLAP
#   Standalone   /Applications
#
# ~/Library would avoid the admin prompt, but a plugin installed for one user
# is invisible to a DAW running as another, and every other audio installer on
# the platform uses these paths. Consistency is worth one password.
#
# SIGNING. This produces an UNSIGNED package. Gatekeeper will refuse to open it
# by double-click; right-click -> Open works, and is what the read-me says. To
# sign for real distribution:
#
#   productbuild --sign "Developer ID Installer: <name>" ...
#   xcrun notarytool submit ... && xcrun stapler staple <pkg>
#
# which needs a paid Apple Developer account and is the last step before public
# release, not a build-time concern.
set -eu

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD="${OTR_BUILD_DIR:-$HERE/build-cmake}"
ASSETS="$BUILD/assets"
WORK="$HERE/build-installer"
DIST="$HERE/dist"
RES="$HERE/installer"

VERSION="0.1.0"
PKGID="org.saldev.wavelab"
TITLE="On The Road — Wave Lab"

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

[ "$(uname -s)" = "Darwin" ] || fail "this script is for macOS"
command -v pkgbuild     >/dev/null || fail "pkgbuild not found (Command Line Tools)"
command -v productbuild >/dev/null || fail "productbuild not found"
[ -d "$ASSETS" ] || fail "no $ASSETS -- run build-au.sh first"

rm -rf "$WORK"; mkdir -p "$WORK" "$DIST"

# ---- one component package per format --------------------------------
#
# Each is built from a staging root holding exactly the one bundle, so a
# component can be deselected in the installer without affecting the others.
#
# BundleIsRelocatable=false on every one of them. This is the single most
# important flag here and the default is wrong for plugins: left true, the
# installer looks for an EXISTING copy of the bundle anywhere on the disk and
# installs over THAT instead of the path chosen above. A user who once dragged
# a copy to their Desktop gets the update written to their Desktop, the real
# plugin left stale, and no error anywhere.
component() {   # $1 = short name, $2 = bundle path, $3 = install location
    local name="$1" bundle="$2" dest="$3"
    [ -d "$bundle" ] || return 1

    local root="$WORK/root-$name"
    mkdir -p "$root"
    cp -R "$bundle" "$root/"

    local plist="$WORK/$name-components.plist"
    pkgbuild --analyze --root "$root" "$plist" >/dev/null

    # ADD the key, do not edit it. `pkgbuild --analyze` omits
    # BundleIsRelocatable entirely for .component/.vst3/.clap and writes it only
    # for the .app -- so a loop that edits existing occurrences silently does
    # nothing for three of the four, and the omitted default is relocatable.
    # That is the failure this flag exists to prevent, arrived at by way of
    # believing the edit had worked. Walk the array by index instead, Set if
    # present and Add if not.
    local i=0
    while /usr/libexec/PlistBuddy -c "Print :$i:RootRelativeBundlePath" "$plist" \
              >/dev/null 2>&1; do
        /usr/libexec/PlistBuddy -c "Set :$i:BundleIsRelocatable false" "$plist" \
              >/dev/null 2>&1 \
        || /usr/libexec/PlistBuddy -c "Add :$i:BundleIsRelocatable bool false" \
              "$plist" >/dev/null 2>&1
        i=$((i + 1))
    done
    [ "$i" -gt 0 ] || fail "$name: pkgbuild --analyze found no bundle in $root"

    pkgbuild --root "$root" \
             --component-plist "$plist" \
             --identifier "$PKGID.$name" \
             --version "$VERSION" \
             --install-location "$dest" \
             "$WORK/$name.pkg" >/dev/null
    echo "  $name -> $dest"
    return 0
}

say "== components =="
shopt -s nullglob
HAVE_AU=0 HAVE_VST3=0 HAVE_CLAP=0 HAVE_APP=0
for f in "$ASSETS"/*.component; do component au   "$f" "/Library/Audio/Plug-Ins/Components" && HAVE_AU=1;   done
for f in "$ASSETS"/*.vst3;      do component vst3 "$f" "/Library/Audio/Plug-Ins/VST3";       HAVE_VST3=1; done
for f in "$ASSETS"/*.clap;      do component clap "$f" "/Library/Audio/Plug-Ins/CLAP";       HAVE_CLAP=1; done
for f in "$ASSETS"/*.app;       do component app  "$f" "/Applications";                      HAVE_APP=1;  done
[ "$HAVE_AU$HAVE_VST3$HAVE_CLAP$HAVE_APP" != "0000" ] || fail "no bundles found in $ASSETS"

# ---- the distribution: what the installer's GUI offers ---------------
#
# Generated rather than kept as a static file so it can only ever list what was
# actually built -- a pkg-ref to a component that does not exist makes
# productbuild fail with a path error that says nothing about the cause. This
# matters because the standalone is genuinely optional (it needs RtAudio).
DISTXML="$WORK/distribution.xml"
{
cat <<XML
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>$TITLE $VERSION</title>
    <organization>org.saldev</organization>
    <!-- customize="always" opens on the component list rather than hiding it
         behind a Customize button, because choosing formats IS the point of
         this installer. -->
    <options customize="always" require-scripts="false" rootVolumeOnly="true"/>
    <domains enable_anywhere="false" enable_currentUserHome="false"
             enable_localSystem="true"/>
    <welcome file="welcome.html" mime-type="text/html"/>
    <conclusion file="conclusion.html" mime-type="text/html"/>
    <background file="background.png" alignment="bottomleft" scaling="none"/>
    <background-darkAqua file="background.png" alignment="bottomleft" scaling="none"/>
    <choices-outline>
XML
[ "$HAVE_AU"   = 1 ] && echo '        <line choice="au"/>'
[ "$HAVE_VST3" = 1 ] && echo '        <line choice="vst3"/>'
[ "$HAVE_CLAP" = 1 ] && echo '        <line choice="clap"/>'
[ "$HAVE_APP"  = 1 ] && echo '        <line choice="app"/>'
cat <<XML
    </choices-outline>
XML
if [ "$HAVE_AU" = 1 ]; then cat <<XML
    <choice id="au" visible="true" title="Audio Unit (AU)"
            description="For Logic Pro, GarageBand, and any AU host. Installs to /Library/Audio/Plug-Ins/Components.">
        <pkg-ref id="$PKGID.au"/>
    </choice>
    <pkg-ref id="$PKGID.au" version="$VERSION" onConclusion="none">au.pkg</pkg-ref>
XML
fi
if [ "$HAVE_VST3" = 1 ]; then cat <<XML
    <choice id="vst3" visible="true" title="VST3"
            description="For Cubase, Nuendo, REAPER, Studio One and other VST3 hosts. Installs to /Library/Audio/Plug-Ins/VST3.">
        <pkg-ref id="$PKGID.vst3"/>
    </choice>
    <pkg-ref id="$PKGID.vst3" version="$VERSION" onConclusion="none">vst3.pkg</pkg-ref>
XML
fi
if [ "$HAVE_CLAP" = 1 ]; then cat <<XML
    <choice id="clap" visible="true" title="CLAP"
            description="For Bitwig Studio, REAPER and other CLAP hosts. Installs to /Library/Audio/Plug-Ins/CLAP.">
        <pkg-ref id="$PKGID.clap"/>
    </choice>
    <pkg-ref id="$PKGID.clap" version="$VERSION" onConclusion="none">clap.pkg</pkg-ref>
XML
fi
if [ "$HAVE_APP" = 1 ]; then cat <<XML
    <choice id="app" visible="true" title="Standalone application"
            description="Runs the amplifier on its own, without a DAW, using any Core Audio input and output. Installs to /Applications.">
        <pkg-ref id="$PKGID.app"/>
    </choice>
    <pkg-ref id="$PKGID.app" version="$VERSION" onConclusion="none">app.pkg</pkg-ref>
XML
fi
echo '</installer-gui-script>'
} > "$DISTXML"

# ---- installer resources --------------------------------------------
RESDIR="$WORK/resources"
mkdir -p "$RESDIR"
for f in welcome.html conclusion.html background.png; do
    [ -f "$RES/$f" ] && cp "$RES/$f" "$RESDIR/"
done

say "== building the package =="
OUT="$DIST/OTR-nodal-DK-$VERSION.pkg"
productbuild --distribution "$DISTXML" \
             --package-path "$WORK" \
             --resources "$RESDIR" \
             "$OUT" >/dev/null || fail "productbuild failed"

say "== result =="
ls -lh "$OUT" | awk '{print "  "$5"  "$9}'
echo
echo "  Components:"
for c in au vst3 clap app; do
    [ -f "$WORK/$c.pkg" ] && echo "    $c.pkg"
done
cat <<EOF

  UNSIGNED, so Gatekeeper will refuse a double-click on another Mac.
  Right-click -> Open is the documented way in, or sign it:

      productbuild --sign "Developer ID Installer: <name>" ...

  Test it here without installing:
      installer -pkg "$OUT" -target / -dumplog   # needs sudo, DOES install
EOF
