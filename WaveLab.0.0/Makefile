BUNDLE = OnTheRoadWaveLab_v0.lv2
PLUG   = WaveLab_v0.so
GUI    = WaveLab_v0_gui.so

CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma
LDFLAGS = -shared -lm

GUI_CFLAGS = $(shell pkg-config --cflags cairo x11)
GUI_LIBS   = $(shell pkg-config --libs cairo x11)

all: $(PLUG) $(GUI)

$(PLUG): wavelab.c ts.h amp3.h fir.h
	cc $(CFLAGS) $< -o $@ $(LDFLAGS)

$(GUI): wavelab_gui.c
	cc $(CFLAGS) $(GUI_CFLAGS) $< -o $@ -shared $(GUI_LIBS) -lm

install: all
	mkdir -p ~/.lv2/$(BUNDLE)
	cp $(PLUG) $(GUI) WaveLab_v0.ttl manifest.ttl ~/.lv2/$(BUNDLE)/

clean:
	rm -f $(PLUG) $(GUI)
