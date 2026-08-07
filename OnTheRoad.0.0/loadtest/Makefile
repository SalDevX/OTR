BUNDLE = OnTheRoad_Load.lv2
PLUG   = OnTheRoad_Load.so
CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma
LDFLAGS = -shared -lm

all: $(PLUG)

$(PLUG): load.c
	cc $(CFLAGS) $< -o $@ $(LDFLAGS)

install: all
	mkdir -p ~/.lv2/$(BUNDLE)
	cp $(PLUG) OnTheRoad_Load.ttl manifest.ttl ~/.lv2/$(BUNDLE)/

clean:
	rm -f $(PLUG)
