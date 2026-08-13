BUNDLE = OnTheRoadWaveLabGuard_v1.lv2
PLUG   = WaveLab_v1.so
GUI    = WaveLab_v1_gui.so

CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma
LDFLAGS = -shared -lm

# xext is for XShapeCombineMask: the top-level (standalone) window is shaped
# to the same rounded rect the covering is clipped to.
GUI_CFLAGS = $(shell pkg-config --cflags cairo x11 xext)
GUI_LIBS   = $(shell pkg-config --libs cairo x11 xext)

all: $(PLUG) $(GUI)

$(PLUG): wavelab.c ts.h amp_pp.h pre.h fir.h spk.h cab.h
	cc $(CFLAGS) $< -o $@ $(LDFLAGS)

$(GUI): wavelab_gui.c knob.h
	cc $(CFLAGS) $(GUI_CFLAGS) $< -o $@ -shared $(GUI_LIBS) -lm

# Install by rename, never by cp over the target.
#
# cp truncates and rewrites in place, which reuses the inode -- so a host
# that already has the old library mapped keeps that mapping while its
# contents change underneath it. That is what produced the burst of
# JackPosixProcessSync / ClientKill errors on every install, and it can
# leave a running REAPER executing a half-updated image. Writing to a
# temporary name and mv'ing over creates a NEW inode: the running process
# keeps the old file cleanly until it unloads, and the next dlopen gets the
# new one. mv within the same filesystem is atomic.
install: all
	mkdir -p ~/.lv2/$(BUNDLE)
	@for f in $(PLUG) $(GUI) WaveLab_v1.ttl manifest.ttl; do \
	    cp $$f ~/.lv2/$(BUNDLE)/.$$f.new && \
	    mv -f ~/.lv2/$(BUNDLE)/.$$f.new ~/.lv2/$(BUNDLE)/$$f || exit 1; \
	done
# Photographic skin parts. Optional by design: the GUI falls back to its
# procedural draw per missing file, so an empty or absent skin/ is not an
# error and must not fail the install.
	@if [ -d skin ]; then \
	    mkdir -p ~/.lv2/$(BUNDLE)/skin; \
	    for f in skin/*.png; do \
	        [ -e "$$f" ] || continue; \
	        b=$$(basename $$f); \
	        cp $$f ~/.lv2/$(BUNDLE)/skin/.$$b.new && \
	        mv -f ~/.lv2/$(BUNDLE)/skin/.$$b.new ~/.lv2/$(BUNDLE)/skin/$$b || exit 1; \
	        echo "  skin: $$b"; \
	    done; \
	fi
	@echo "installed to ~/.lv2/$(BUNDLE) at $$(date +%H:%M:%S)"
	@echo "NOTE: a running host keeps the previous library mapped."
	@echo "      Quit REAPER fully and restart to pick this up."

# ---- no-GUI twin ----------------------------------------------------
#
# The same DSP sources under a different URI, with no ui:ui in the TTL and no
# GUI binary shipped. It installs as its OWN bundle so both can be loaded in a
# single REAPER session and A/B'd against each other.
#
# It exists to settle one question: when the plugin spikes, is it the DSP or
# is it the UI? This build has no UI to blame. If it is clean and the normal
# build is not, the difference is the GUI; if both spike, the GUI is innocent.
#
# The DSP object is compiled from the identical sources -- only OTR_URI
# differs, so the audio path is not a variable in the comparison.
NOGUI_BUNDLE = OnTheRoadWaveLabGuard_v1_nogui.lv2
NOGUI_URI    = urn:saldev:otrwavelabguard_v1_nogui
NOGUI_PLUG   = WaveLab_v1_nogui.so

$(NOGUI_PLUG): wavelab.c ts.h amp_pp.h pre.h fir.h spk.h cab.h
	cc $(CFLAGS) -DOTR_URI='"$(NOGUI_URI)"' $< -o $@ $(LDFLAGS)

nogui: $(NOGUI_PLUG)
	@python3 mknogui_ttl.py

install-nogui: nogui
	mkdir -p ~/.lv2/$(NOGUI_BUNDLE)
	@cp $(NOGUI_PLUG) ~/.lv2/$(NOGUI_BUNDLE)/.$(NOGUI_PLUG).new && \
	    mv -f ~/.lv2/$(NOGUI_BUNDLE)/.$(NOGUI_PLUG).new ~/.lv2/$(NOGUI_BUNDLE)/$(NOGUI_PLUG)
	@cp WaveLab_v1_nogui.ttl ~/.lv2/$(NOGUI_BUNDLE)/.t.new && \
	    mv -f ~/.lv2/$(NOGUI_BUNDLE)/.t.new ~/.lv2/$(NOGUI_BUNDLE)/WaveLab_v1_nogui.ttl
	@cp manifest_nogui.ttl ~/.lv2/$(NOGUI_BUNDLE)/.m.new && \
	    mv -f ~/.lv2/$(NOGUI_BUNDLE)/.m.new ~/.lv2/$(NOGUI_BUNDLE)/manifest.ttl
	@echo "installed to ~/.lv2/$(NOGUI_BUNDLE) at $$(date +%H:%M:%S)"
	@echo "      shows up as \"On The Road Wave Lab 0.1 NO GUI\""

clean:
	rm -f $(PLUG) $(GUI) $(NOGUI_PLUG) WaveLab_v1_nogui.ttl manifest_nogui.ttl
