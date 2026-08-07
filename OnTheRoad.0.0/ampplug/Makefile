BUNDLE = OnTheRoad_Amp.lv2
PLUG   = OnTheRoad_Amp.so
CFLAGS = -O3 -fPIC -Wall -Wextra -mavx2 -mfma -I..
LDFLAGS = -shared -lm

all: $(PLUG)

$(PLUG): ampplug.c ../amp3.h ../fir.h ../fir2.h
	cc $(CFLAGS) $< -o $@ $(LDFLAGS)

install: all
	mkdir -p ~/.lv2/$(BUNDLE)
	cp $(PLUG) OnTheRoad_Amp.ttl manifest.ttl ~/.lv2/$(BUNDLE)/

clean:
	rm -f $(PLUG)
