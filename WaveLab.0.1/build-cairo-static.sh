#!/usr/bin/env bash
# Build cairo and its dependencies as STATIC libraries.
#
#   bash build-cairo-static.sh [srcdir] [prefix]
#
# WHY. macOS ships neither cairo nor pixman, and a plugin cannot require its
# customers to install Homebrew. The panel is 762 cairo calls, so the choice is
# static cairo or no GUI on macOS at all. On Linux the system cairo is used
# instead and this script is only ever run to check that the flag set still
# works -- which is exactly what it is for here.
#
# WHAT GETS BUILT, and what deliberately does not:
#
#   pixman   cairo's rasteriser. Not optional.
#   libpng   only because the panel loads its photographic skin with
#            cairo_image_surface_create_from_png(). Without PNG that symbol
#            does not exist and the link fails, even though a missing skin file
#            is handled at runtime. zlib underneath it is a system library on
#            both platforms, so it is linked dynamically and not built here.
#   cairo    image surface plus ONE font backend and nothing else. No xlib, no
#            xcb, no PDF/PS/SVG/script, no gobject: the panel draws into an
#            image surface and writes text, and every other backend is weight
#            in a plugin binary that ships to strangers.
#
# THE FONT BACKEND IS THE PLATFORM DIFFERENCE. cairo's "toy" text API --
# cairo_select_font_face/cairo_show_text, which this panel uses throughout --
# needs a font backend or it silently draws nothing. On macOS that is quartz,
# which is CoreText and therefore already on every Mac: no freetype, no
# fontconfig, no extra static libraries. On Linux it is freetype/fontconfig,
# which are present anyway.
set -eu

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="${1:-$HERE/cairosrc}"
PREFIX="${2:-$HERE/cairo-static}"
JOBS="$( (command -v sysctl >/dev/null && sysctl -n hw.ncpu) 2>/dev/null || nproc || echo 4)"

PIXMAN=pixman-0.42.2
LIBPNG=libpng-1.6.40
CAIRO=cairo-1.16.0

say()  { printf '\033[1m%s\033[0m\n' "$*"; }
fail() { printf '\033[1;31mERROR:\033[0m %s\n' "$*" >&2; exit 1; }

[ -d "$SRC" ] || fail "no source directory $SRC (expects the three tarballs)"
mkdir -p "$PREFIX" "$SRC/build"

case "$(uname -s)" in
  Darwin) FONT_FLAGS="--enable-quartz --enable-quartz-font --disable-ft --disable-fc"
          # Match the plugin, or the static archives cannot be linked into it.
          export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-10.15}"
          ARCHFLAGS="${ARCHFLAGS:--arch $(uname -m)}"
          export CFLAGS="${CFLAGS:-} -O2 $ARCHFLAGS"
          export LDFLAGS="${LDFLAGS:-} $ARCHFLAGS"
          say "== macOS: quartz font backend, ${ARCHFLAGS}, target $MACOSX_DEPLOYMENT_TARGET" ;;
  *)      FONT_FLAGS="--enable-ft --enable-fc --disable-quartz"
          export CFLAGS="${CFLAGS:-} -O2 -fPIC"
          say "== not macOS: freetype/fontconfig backend (this is the flag check)" ;;
esac

unpack() {  # $1 = basename
    [ -d "$SRC/build/$1" ] && return 0
    local tarball
    tarball="$(ls "$SRC/$1".tar.* 2>/dev/null | head -1)"
    [ -n "$tarball" ] || fail "missing tarball for $1 in $SRC"
    tar -xf "$tarball" -C "$SRC/build"
}

say "== pixman =="
unpack "$PIXMAN"
( cd "$SRC/build/$PIXMAN"
  [ -f Makefile ] || ./configure --prefix="$PREFIX" \
        --enable-static --disable-shared \
        --disable-gtk --disable-libpng --disable-arm-a64-neon >/dev/null
  make -j"$JOBS" >/dev/null && make install >/dev/null ) || fail "pixman failed"

say "== libpng =="
unpack "$LIBPNG"
( cd "$SRC/build/$LIBPNG"
  [ -f Makefile ] || ./configure --prefix="$PREFIX" \
        --enable-static --disable-shared >/dev/null
  make -j"$JOBS" >/dev/null && make install >/dev/null ) || fail "libpng failed"

say "== cairo =="
unpack "$CAIRO"
( cd "$SRC/build/$CAIRO"
  export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
  # cairo 1.16 is from 2018 and its test tree still writes `typedef int bool;`,
  # which a C23 compiler rejects. AppleClang 14 defaults to gnu17 and never
  # trips on it; a current gcc does. Pin the standard so one script builds on
  # both rather than only on the machine it happened to be written on.
  export CFLAGS="$CFLAGS -std=gnu17"
  [ -f Makefile ] || ./configure --prefix="$PREFIX" \
        --enable-static --disable-shared \
        --enable-image --enable-png $FONT_FLAGS \
        --disable-xlib --disable-xlib-xrender --disable-xcb \
        --disable-gobject --disable-script --disable-interpreter \
        --disable-ps --disable-pdf --disable-svg \
        --disable-trace --disable-valgrind >/dev/null
  make -j"$JOBS" >/dev/null && make install >/dev/null ) || fail "cairo failed"

say "== result =="
ls -la "$PREFIX/lib"/*.a 2>/dev/null | awk '{print "  "$5" "$9}'
cat <<EOF

  Link the plugin against these, newest first:
      $PREFIX/lib/libcairo.a
      $PREFIX/lib/libpixman-1.a
      $PREFIX/lib/libpng16.a
  plus system zlib (-lz), and on macOS the frameworks cairo's quartz backend
  needs: -framework CoreGraphics -framework CoreText -framework CoreFoundation

  In CMake:
      -DWAVELAB_CAIRO_STATIC=$PREFIX
EOF
