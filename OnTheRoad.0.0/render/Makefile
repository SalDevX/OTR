CFLAGS = -O3 -Wall -Wextra -mavx2 -mfma -I..
all: otr-render
otr-render: otr-render.c ../amp.h
	cc $(CFLAGS) $< -o $@ -lm
install: all
	mkdir -p ~/bin && cp otr-render ~/bin/
clean:
	rm -f otr-render
