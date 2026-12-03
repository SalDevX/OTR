/* audio_settings.h -- the standalone's Audio settings: which interface, which
 * input channel, stereo or mono out, and the buffer size. A small window of
 * its own (X11 + cairo), opened from the gear in the amp window, and a file
 * that remembers the choices: ~/.config/wavelab/audio.conf.
 */
#ifndef WAVELAB_AUDIO_SETTINGS_H
#define WAVELAB_AUDIO_SETTINGS_H

#include <jack/jack.h>

/* Output modes. Mono is the fitted mic blend (Mic Width at 0), which is the
   voicing the cabinets were fitted against, not the left channel alone. */
enum { AS_OUT_STEREO, AS_OUT_MONO_BOTH, AS_OUT_MONO_1, AS_OUT_MONO_2, AS_OUT_N };

/* client is NULL under the PulseAudio backend: then the interface and input
   are the system's choice and only output mode and buffer apply. */
void as_init(jack_client_t* client, jack_port_t* in, jack_port_t* out,
             jack_port_t* out_r, double rate);

/* Load the saved settings and apply them. With none saved and `connect`
   set, pick an interface (one with inputs and outputs, a USB/external one
   before the built-in card) and wire it. Returns 1 if anything was wired. */
int  as_start(int connect);

/* The amp window's gear (OtrStandaloneSettings.open). */
void as_open(void* handle);

/* The amp's own window, so the settings window can stay above it. */
void as_set_parent(unsigned long x11_window);

/* Call from the main loop: the settings window's events and redraws. */
void as_pump(void);

/* Put back what as_start changed outside this process (the buffer size). */
void as_shutdown(void);

/* Realtime-safe reads for the audio thread. */
int  as_out_mode(void);

/* Count a dropout (the xrun callback). */
void as_count_xrun(void);

#endif
