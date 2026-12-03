# -I../WaveLab.0.2 for otr_standalone.h, the one interface the amp window and
# this program share (the gear that opens Audio settings).
CFLAGS  = -O2 -Wall -Wextra -I../WaveLab.0.2 $(shell pkg-config --cflags jack libpulse-simple cairo)
LIBS    = $(shell pkg-config --libs jack libpulse-simple x11 cairo) -ldl -lpthread -lm

# ports.inc here is a SYMLINK to ../WaveLab.0.2/ports.inc (0.1's until
# 2026-12-03, when 0.2 became the shipping plug-in), not a copy. It was a
# copy, and it silently fell 16 ports behind the plugin it exists to host --
# a debugging tool that disagrees with the thing it loads is worse than none.

BINDIR  = $(HOME)/.local/bin
APPDIR  = $(HOME)/.local/share/applications
ICONDIR = $(HOME)/.local/share/icons/hicolor/256x256/apps

all: wavelab-jack

wavelab-jack: wavelab-jack.c audio_settings.c audio_settings.h ports.inc ../WaveLab.0.2/otr_standalone.h
	cc $(CFLAGS) wavelab-jack.c audio_settings.c -o $@ $(LIBS)

install: wavelab-jack
	install -Dm755 wavelab-jack $(BINDIR)/wavelab-jack

# ---- desktop application --------------------------------------------
#
# `wavelab` is the launcher a human runs: it finds the bundle, forwards any
# arguments and lets the binary probe for a backend. The .desktop entry puts
# it in the application menu.
#
# The PLUGIN bundle is installed separately, by the Makefile in WaveLab.0.2 --
# this target deliberately does not reach into that one. Installing the app
# without the plugin gives a clear error from the launcher rather than a
# half-installed pair.
install-app: wavelab-jack
	install -Dm755 wavelab-jack $(BINDIR)/wavelab-jack
	install -Dm755 wavelab      $(BINDIR)/wavelab
# Exec is rewritten to an ABSOLUTE path at install time. The file in the tree
# says `Exec=wavelab` because that is what a human types, but a desktop
# session does not reliably have ~/.local/bin on PATH -- it depends on whether
# the display manager sourced a login shell, which varies by distribution. A
# menu entry that works on this machine and not the next one is the exact
# failure this launcher exists to avoid.
	install -Dm644 wavelab.desktop $(APPDIR)/wavelab.desktop
	@sed -i 's|^Exec=wavelab$$|Exec=$(BINDIR)/wavelab|' $(APPDIR)/wavelab.desktop
	@if [ -f wavelab.png ]; then install -Dm644 wavelab.png $(ICONDIR)/wavelab.png; \
	 else echo "  (no wavelab.png -- the menu entry will use a generic icon)"; fi
	@command -v update-desktop-database >/dev/null 2>&1 && \
	    update-desktop-database $(APPDIR) 2>/dev/null || true
	@echo "installed: $(BINDIR)/wavelab  and  $(APPDIR)/wavelab.desktop"
	@echo "run 'wavelab' from anywhere, or find 'Wave Lab' in the menu."
	@echo "NOTE: the PLUGIN is installed by WaveLab.0.2/Makefile -- 'make install' there."

uninstall-app:
	rm -f $(BINDIR)/wavelab $(BINDIR)/wavelab-jack
	rm -f $(APPDIR)/wavelab.desktop $(ICONDIR)/wavelab.png

clean:
	rm -f wavelab-jack

.PHONY: all install install-app uninstall-app clean
