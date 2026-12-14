// MTFRecompMP: entry point called by mtf-recompiled before guest modules load.
//
// Phase 3 scaffold: validates the plugin ABI and supported game build, logs lifecycle milestones, and stays dormant
// until Phase 4 wires the NPLN mod core, UI pages, and online client redirect.
#include "mod.h"

#include <stdio.h>
#include <string.h>

const MtfPluginApi *g_api;

static void on_game_loaded(void *user) {
    (void)user;
    mod_log("game loaded: main=%#llx sdk=%#llx",
            (unsigned long long)(g_api->module_base ? g_api->module_base("main") : 0),
            (unsigned long long)(g_api->module_base ? g_api->module_base("sdk") : 0));
}

static void on_module_loaded(const char *name, uint64_t base, uint64_t size, void *user) {
    (void)user;
    mod_log("module loaded: %s base=%#llx size=%#llx",
            name ? name : "?", (unsigned long long)base, (unsigned long long)size);
}

static void on_exit_cb(void *user) {
    (void)user;
    mod_log("shutting down");
}

MTF_PLUGIN_EXPORT int mtf_plugin_init(const MtfPluginApi *api, uint32_t api_version, const char **message) {
    static char why[256];
    if (!api || api_version < MTF_PLUGIN_API_VERSION ||
        !MTF_PLUGIN_HAS(api, log) || !MTF_PLUGIN_HAS(api, override_symbol) ||
        !MTF_PLUGIN_HAS(api, override_address) || !MTF_PLUGIN_HAS(api, call_original) ||
        !MTF_PLUGIN_HAS(api, on_game_loaded) || !MTF_PLUGIN_HAS(api, on_module_loaded) ||
        !MTF_PLUGIN_HAS(api, call) || !MTF_PLUGIN_HAS(api, guest_symbol) ||
        !MTF_PLUGIN_HAS(api, module_base)) {
        snprintf(why, sizeof why, "MTFRecompMP %s needs mtf-recompiled plugin API %u or newer.",
                 MTFMP_VERSION, (unsigned)MTF_PLUGIN_API_VERSION);
        if (message) *message = why;
        return 1;
    }

    if (api->game_version && *api->game_version && strcmp(api->game_version, MTFMP_GAME_VERSION) != 0) {
        snprintf(why, sizeof why, "MTFRecompMP %s supports Mario Tennis Fever %s (found %s).",
                 MTFMP_VERSION, MTFMP_GAME_VERSION, api->game_version);
        if (message) *message = why;
        return 1;
    }

    g_api = api;
    mod_log("MTFRecompMP %s initialized on mtf-recompiled %s (game %s)",
            MTFMP_VERSION,
            api->port_version ? api->port_version : "?",
            api->game_version ? api->game_version : "?");

    api->on_game_loaded(on_game_loaded, NULL);
    api->on_module_loaded(on_module_loaded, NULL);
    if (MTF_PLUGIN_HAS(api, on_exit)) api->on_exit(on_exit_cb, NULL);
    return 0;
}
