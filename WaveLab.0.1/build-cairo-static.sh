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
  Darwin) # quartz-FONT yes, quartz-SURFACE no. They are separate backends and
          # only the font one is needed: the panel renders into a cairo IMAGE
          # surface and otr_view_cocoa.m blits that out as a CGImage, so the
          # quartz surface backend is code this plugin never calls. It is also
          # the part of cairo 1.16 most likely to fail against a modern SDK,
          # because it reaches for CoreGraphics entry points Apple has since
          # moved or made private. Building a backend nobody calls in order to
          # fail on it would be a poor trade.
          FONT_FLAGS="--disable-quartz --enable-quartz-font --disable-ft --disable-fc"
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
    # These tarballs ship pre-generated autotools output. If make decides
    # configure.ac is newer than configure -- which timestamps surviving a trip
    # through FAT32 make quite likely -- it tries to re-run aclocal/automake,
    # which are not installed on a stock Mac. The regeneration then fails
    # QUIETLY through automake's `missing` shim and leaves no libtool script,
    # and the first sign of it is "../libtool: No such file or directory" from
    # a compile step. Touching them in dependency order says "already current".
    # ORDER MATTERS, and getting it wrong looks exactly like getting it right
    # until make runs: each generated file must end up NEWER than what it is
    # generated FROM, or make regenerates it. The chain is
    #   configure.ac/.am  ->  aclocal.m4  ->  configure, config.h.in
    #                                     ->  Makefile.in
    # The first attempt touched the sources last, which made them newest and
    # asked for exactly the aclocal run it was trying to avoid.
    ( cd "$SRC/build/$1" || exit 0
      find . \( -name 'configure.ac' -o -name 'configure.in' \
              -o -name 'acinclude.m4' -o -name 'Makefile.am' \) \
           -exec touch {} + 2>/dev/null || true
      sleep 1
      touch aclocal.m4 2>/dev/null || true
      sleep 1
      touch configure config.h.in stamp-h.in 2>/dev/null || true
      sleep 1
      find . -name 'Makefile.in' -exec touch {} + 2>/dev/null || true )
}

# Configure with the log kept. Hiding it is how a failure turns into a
# mystery three steps later; on the first Mac run it did exactly that.
conf() {   # $1 = dir, rest = configure args
    local dir="$1"; shift
    local sig="$*"
    ( cd "$dir"
      # Re-configure when the FLAGS CHANGE, not just when there is no Makefile.
      # Skipping on "Makefile exists" alone means editing this script has no
      # effect on a tree that was already built -- you change a flag, rebuild,
      # and get the old binary with no warning. That is how an afternoon goes.
      if [ -f Makefile ] && [ -f .conf-args ] \
         && [ "$(cat .conf-args 2>/dev/null)" = "$sig" ]; then
          : # already configured with exactly these arguments
      else
          [ -f Makefile ] && { make distclean >/dev/null 2>&1 || true; }
          ./configure "$@" >config-run.log 2>&1 || {
              echo "--- configure failed, last 25 lines ---" >&2
              tail -25 config-run.log >&2
              exit 1
          }
          printf '%s' "$sig" > .conf-args
      fi
      # libtool is generated by configure and is what actually compiles each
      # object. If it is missing the tree is unbuildable, and saying so here
      # beats forty identical errors from make.
      [ -f libtool ] || { echo "--- no libtool generated; configure tail ---" >&2
                          tail -25 config-run.log >&2; exit 1; } )
}

say "== pixman =="
unpack "$PIXMAN"
conf "$SRC/build/$PIXMAN" --prefix="$PREFIX" --enable-static --disable-shared \
     --disable-gtk --disable-libpng --disable-arm-a64-neon || fail "pixman configure failed"
( cd "$SRC/build/$PIXMAN" && make -j"$JOBS" >/dev/null && make install >/dev/null ) \
    || fail "pixman build failed"

say "== libpng =="
unpack "$LIBPNG"
conf "$SRC/build/$LIBPNG" --prefix="$PREFIX" --enable-static --disable-shared \
    || fail "libpng configure failed"
( cd "$SRC/build/$LIBPNG" && make -j"$JOBS" >/dev/null && make install >/dev/null ) \
    || fail "libpng build failed"

say "== cairo =="
unpack "$CAIRO"
export PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
# cairo 1.16 is from 2018 and its test tree still writes `typedef int bool;`,
# which a C23 compiler rejects. AppleClang 14 defaults to gnu17 and never trips
# on it; a current gcc does. Pin the standard so one script builds on both
# rather than only on the machine it happened to be written on.
export CFLAGS="$CFLAGS -std=gnu17"
conf "$SRC/build/$CAIRO" --prefix="$PREFIX" \
     --enable-static --disable-shared \
     --enable-image --enable-png $FONT_FLAGS \
     --disable-xlib --disable-xlib-xrender --disable-xcb \
     --disable-gobject --disable-script --disable-interpreter \
     --disable-ps --disable-pdf --disable-svg \
     --disable-trace --disable-valgrind || fail "cairo configure failed"
( cd "$SRC/build/$CAIRO" && make -j"$JOBS" >/dev/null && make install >/dev/null ) \
    || fail "cairo build failed"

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
