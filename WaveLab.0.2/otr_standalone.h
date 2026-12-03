/* otr_standalone.h -- what the Wave Lab standalone offers its own GUI.
 *
 * The amp window is an LV2 UI, the same one a DAW shows. The standalone app
 * passes this ONE extra feature when it instantiates it; a DAW never does.
 * Its presence is what makes the window draw the gear (audio settings) in
 * its corner, so inside a host there is no button that would do nothing.
 *
 * Shared by wavelab_gui.c and standalone/wavelab-jack.c: change both or
 * neither.
 */
#ifndef OTR_STANDALONE_H
#define OTR_STANDALONE_H

#define OTR_STANDALONE_SETTINGS_URI "urn:saldev:wavelab#standaloneSettings"

typedef struct {
    void* handle;
    /* Open (or raise) the standalone's audio settings window. Called on the
       UI thread, from inside the UI's idle/event handling. */
    void (*open)(void* handle);
} OtrStandaloneSettings;

#endif
