// MTFRecompMP: shared declarations across native/src.
#ifndef MTFMP_MOD_H
#define MTFMP_MOD_H

#include "mtf_plugin.h"
#include "mtf_ui.h"

#include <stddef.h>
#include <stdint.h>

// Supported Mario Tennis Fever build (Update 1.1.1, v327680).
#define MTFMP_GAME_VERSION "1.1.1"

#ifndef MTFMP_VERSION
#define MTFMP_VERSION "0.1.0"
#endif

// Active runtime plugin API table (set during mtf_plugin_init).
extern const MtfPluginApi *g_api;

// The text of key in the mod's catalogs for the player's language, else en (i18n.c).
const char *mod_tr(const char *key, const char *en);

// One line into mtfmp's log and the runtime's log (core_host.c).
void mod_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// 1 when text asks printf for what en asks: the same conversions, in the same order (core_host.c).
int mod_same_conversions(const char *text, const char *en);

#endif
