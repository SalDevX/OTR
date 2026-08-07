CFLAGS  = -O2 -Wall -Wextra $(shell pkg-config --cflags jack)
LIBS    = $(shell pkg-config --libs jack x11) -ldl -lpthread -lm

all: wavelab-jack

wavelab-jack: wavelab-jack.c ports.inc
	cc $(CFLAGS) $< -o $@ $(LIBS)

install: wavelab-jack
	install -Dm755 wavelab-jack $(HOME)/.local/bin/wavelab-jack

clean:
	rm -f wavelab-jack
