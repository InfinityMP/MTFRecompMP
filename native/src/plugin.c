// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// MTFRecompMP: entry point called by mtf-recompiled before guest modules load.
#include "net.h"
#include "plat_http.h"

#include <stdio.h>
#include <string.h>

const MtfPluginApi *g_api;

uint64_t mtfmp_sym(const char *name) {
    return (g_api && MTF_PLUGIN_HAS(g_api, guest_symbol) && g_api->guest_symbol && name)
             ? g_api->guest_symbol(name)
             : 0;
}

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

static void on_frame(MtfCpu *c, uint64_t frame, void *user) {
    (void)c;
    (void)frame;
    (void)user;
    online_on_frame();
}

static void on_http_log(const char *method, const char *url, int status, size_t bytes, unsigned ms, const char *err) {
    if (!g_cfg.verbose) return;
    if (status > 0) mod_trace("http: %s %s -> %d (%u bytes, %u ms)", method, url, status, (unsigned)bytes, ms);
    else mod_trace("http: %s %s -> ERR %s (%u ms)", method, url, (err && *err) ? err : "no answer", ms);
}

static void on_exit_cb(void *user) {
    (void)user;
    mod_log("shutting down");
    if (g_cfg.mode == MTFMP_ONLINE) {
        seat_exit();
        net_stop();
    }
    mtfmp_log_close();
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
    mtfmp_log_open();
    mtfmp_config_load();
    plat_http_set_logger(on_http_log);
    i18n_start();
    mod_log("MTFRecompMP %s on mtf-recompiled %s, game %s (slot %d, mode %s, debug %d)",
            MTFMP_VERSION,
            api->port_version ? api->port_version : "?",
            api->game_version ? api->game_version : "?",
            g_cfg.slot,
            mtfmp_mode_name(g_cfg.mode),
            g_cfg.verbose ? 1 : 0);

    if (g_cfg.mode == MTFMP_OFF) return 0;

    if (g_cfg.mode == MTFMP_ONLINE && online_install() < 0) {
        g_cfg.mode = MTFMP_TRACE;
        mtfmp_notice(8, K("mtfmp.notice.offline_fallback",
                          "MTFRecompMP: could not start online mode (see mods/mtfmp/mtfmp.log)."), NULL);
    }
    if (g_cfg.mode == MTFMP_ONLINE || (g_cfg.mode == MTFMP_TRACE && g_cfg.net)) {
        if (netsock_install() < 0) {
            mtfmp_notice(8, K("mtfmp.notice.no_network",
                              "MTFRecompMP: host sockets unavailable (see mods/mtfmp/mtfmp.log)."), NULL);
        }
        fiber_install();
    }
    nettrace_install();

    api->on_game_loaded(on_game_loaded, NULL);
    api->on_module_loaded(on_module_loaded, NULL);
    if (MTF_PLUGIN_HAS(api, on_guest_frame) && api->on_guest_frame) api->on_guest_frame(on_frame, NULL);
    if (MTF_PLUGIN_HAS(api, on_exit) && api->on_exit) api->on_exit(on_exit_cb, NULL);

    ui_start();
    if (g_cfg.mode == MTFMP_ONLINE) {
        net_start();
        seat_start();
    }
    return 0;
}
