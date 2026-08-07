BUNDLE = OnTheRoad_v0.lv2
PLUG   = OnTheRoad_v0.so
GUI    = OnTheRoad_v0_gui.so

CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma
LDFLAGS = -shared -lm

GUI_CFLAGS = $(shell pkg-config --cflags cairo x11)
GUI_LIBS   = $(shell pkg-config --libs cairo x11)

all: $(PLUG) $(GUI)

$(PLUG): otr.c
	cc $(CFLAGS) $< -o $@ $(LDFLAGS)

$(GUI): otr_gui.c
	cc $(CFLAGS) $(GUI_CFLAGS) $< -o $@ -shared $(GUI_LIBS) -lm

install: all
	mkdir -p ~/.lv2/$(BUNDLE)
	cp $(PLUG) $(GUI) OnTheRoad_v0.ttl manifest.ttl ~/.lv2/$(BUNDLE)/

clean:
	rm -f $(PLUG) $(GUI)
