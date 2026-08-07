CFLAGS  = -O2 -Wall -Wextra $(shell pkg-config --cflags jack)
LIBS    = $(shell pkg-config --libs jack x11) -ldl -lpthread -lm

# ports.inc here is a SYMLINK to ../WaveLab.0.1/ports.inc, not a copy. It was a
# copy, and it silently fell 16 ports behind the plugin it exists to host --
# a debugging tool that disagrees with the thing it loads is worse than none.

all: wavelab-jack

wavelab-jack: wavelab-jack.c ports.inc
	cc $(CFLAGS) $< -o $@ $(LIBS)

install: wavelab-jack
	install -Dm755 wavelab-jack $(HOME)/.local/bin/wavelab-jack

clean:
	rm -f wavelab-jack
