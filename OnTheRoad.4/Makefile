BUNDLE = OnTheRoad_v4.lv2
PLUG   = OnTheRoad_v4.so
GUI    = OnTheRoad_v4_gui.so

CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma
LDFLAGS = -shared -lm

GUI_CFLAGS = $(shell pkg-config --cflags cairo x11)
GUI_LIBS   = $(shell pkg-config --libs cairo x11)

all: $(PLUG) $(GUI)

$(PLUG): wavelab.c ts.h amp_pp.h pre.h fir.h spk.h cab.h spring.h stack_tf.h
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
	@for f in $(PLUG) $(GUI) OnTheRoad_v4.ttl manifest.ttl; do \
	    cp $$f ~/.lv2/$(BUNDLE)/.$$f.new && \
	    mv -f ~/.lv2/$(BUNDLE)/.$$f.new ~/.lv2/$(BUNDLE)/$$f || exit 1; \
	done
	@echo "installed to ~/.lv2/$(BUNDLE) at $$(date +%H:%M:%S)"
	@echo "NOTE: a running host keeps the previous library mapped."
	@echo "      Quit REAPER fully and restart to pick this up."

clean:
	rm -f $(PLUG) $(GUI)
