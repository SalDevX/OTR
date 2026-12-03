BUNDLE = OnTheRoadWaveLab_v2.lv2
PLUG   = WaveLab_v2.so
GUI    = WaveLab_v2_gui.so

CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma
LDFLAGS = -shared -lm

# xext is for XShapeCombineMask: the top-level (standalone) window is shaped
# to the same rounded rect the covering is clipped to.
GUI_CFLAGS = $(shell pkg-config --cflags cairo x11 xext)
GUI_LIBS   = $(shell pkg-config --libs cairo x11 xext)

all: $(PLUG) $(GUI)

$(PLUG): wavelab.c ts.h amp_pp.h pre.h fir.h spk.h cab.h
	cc $(CFLAGS) $< -o $@ $(LDFLAGS)

$(GUI): wavelab_gui.c knob.h room_art.h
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
	@for f in $(PLUG) $(GUI) WaveLab_v2.ttl manifest.ttl; do \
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
NOGUI_BUNDLE = OnTheRoadWaveLab_v2_nogui.lv2
NOGUI_URI    = urn:saldev:otrwavelab_v2_nogui
NOGUI_PLUG   = WaveLab_v2_nogui.so

$(NOGUI_PLUG): wavelab.c ts.h amp_pp.h pre.h fir.h spk.h cab.h
	cc $(CFLAGS) -DOTR_URI='"$(NOGUI_URI)"' $< -o $@ $(LDFLAGS)

nogui: $(NOGUI_PLUG)
	@python3 mknogui_ttl.py

install-nogui: nogui
	mkdir -p ~/.lv2/$(NOGUI_BUNDLE)
	@cp $(NOGUI_PLUG) ~/.lv2/$(NOGUI_BUNDLE)/.$(NOGUI_PLUG).new && \
	    mv -f ~/.lv2/$(NOGUI_BUNDLE)/.$(NOGUI_PLUG).new ~/.lv2/$(NOGUI_BUNDLE)/$(NOGUI_PLUG)
	@cp WaveLab_v2_nogui.ttl ~/.lv2/$(NOGUI_BUNDLE)/.t.new && \
	    mv -f ~/.lv2/$(NOGUI_BUNDLE)/.t.new ~/.lv2/$(NOGUI_BUNDLE)/WaveLab_v2_nogui.ttl
	@cp manifest_nogui.ttl ~/.lv2/$(NOGUI_BUNDLE)/.m.new && \
	    mv -f ~/.lv2/$(NOGUI_BUNDLE)/.m.new ~/.lv2/$(NOGUI_BUNDLE)/manifest.ttl
	@echo "installed to ~/.lv2/$(NOGUI_BUNDLE) at $$(date +%H:%M:%S)"
	@echo "      shows up as \"On The Road Wave Lab 0.2 NO GUI\""

# ---------------------------------------------------------------- CLAP -----
#
# The CLAP sources were written for the macOS port and had never been built
# on Linux. They are built here for one reason: REAPER's generic (no-GUI)
# parameter panel can only be TYPED INTO for formats that expose a
# value<->text conversion, and LV2 has no such call anywhere in the spec --
# units:unit lets a host render a number, but nothing lets it parse one back.
# CLAP has clap_plugin_params.text_to_value, so the numbers become editable.
#
# Same DSP object as the LV2 build, driven through the same vtable, and
# claptest nulls the two bit-identically -- see the header of wavelab_clap.c.
CLAP_BUNDLE = WaveLab_v2.clap
CLAP_INC    = /home/reaper/BYOD/modules/clap-juce-extensions/clap-libs/clap/include

$(CLAP_BUNDLE): wavelab_clap.c wavelab.c otr_view_x11.c wavelab_gui.c \
                clap_params.inc ts.h amp_pp.h pre.h fir.h spk.h cab.h knob.h \
                stack.h f2b.h spring.h room_art.h
	@python3 mkclap_params.py
	cc $(CFLAGS) -I$(CLAP_INC) $(GUI_CFLAGS) \
	    wavelab_clap.c wavelab.c otr_view_x11.c wavelab_gui.c \
	    -o $@ -shared $(GUI_LIBS) -lm

clap: $(CLAP_BUNDLE)

install-clap: clap
	mkdir -p ~/.clap
	@cp $(CLAP_BUNDLE) ~/.clap/.$(CLAP_BUNDLE).new && \
	    mv -f ~/.clap/.$(CLAP_BUNDLE).new ~/.clap/$(CLAP_BUNDLE)
	@echo "installed to ~/.clap/$(CLAP_BUNDLE) at $$(date +%H:%M:%S)"
	@echo "      rescan CLAP in REAPER; parameters accept typed values"

clean:
	rm -f $(PLUG) $(GUI) $(NOGUI_PLUG) WaveLab_v2_nogui.ttl manifest_nogui.ttl \
	      $(CLAP_BUNDLE)
