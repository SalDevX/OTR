/* The exported CLAP entry point, kept in its own file.
 *
 * clap-wrapper's clap-first build compiles the plugin into a static library
 * and links that same library into the CLAP, the VST3 and the AUv2. Only ONE
 * of those may export `clap_entry`, so the symbol lives here rather than in
 * wavelab_clap.c, and the implementation is reached through three ordinary
 * extern functions.
 */
#include <clap/clap.h>

extern bool        otr_entry_init(const char* plugin_path);
extern void        otr_entry_deinit(void);
extern const void* otr_entry_get_factory(const char* factory_id);

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#endif

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init         = otr_entry_init,
    .deinit       = otr_entry_deinit,
    .get_factory  = otr_entry_get_factory,
};

#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif
