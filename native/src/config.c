// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Settings: MTFMP_* environment variables over mod-settings/mtfmp.ini. Read once at init.
#include "mod.h"
#include "plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MtfmpConfig g_cfg;

static int cfg_setting(const char *key, const char *env, char *out, size_t cap) {
    out[0] = 0;
    if (env && plat_getenv(env, out, cap) && out[0]) return 1;
    if (g_api && MTF_PLUGIN_HAS(g_api, setting_get) && g_api->setting_get && g_api->setting_get(key, out, cap) && out[0])
        return 1;
    out[0] = 0;
    return 0;
}

const char *mtfmp_mode_name(MtfmpMode m) {
    return m == MTFMP_TRACE ? "trace" : m == MTFMP_ONLINE ? "online" : "off";
}

void mtfmp_config_load(void) {
    char v[1024];
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.mode = MTFMP_ONLINE;

    char env_mode[64] = "";
    int has_env_mode = plat_getenv("MTFMP_MODE", env_mode, sizeof env_mode) && env_mode[0];
    if (has_env_mode) {
        snprintf(v, sizeof v, "%s", env_mode);
    } else if (!(g_api && MTF_PLUGIN_HAS(g_api, setting_get) && g_api->setting_get &&
                 g_api->setting_get("mode", v, sizeof v))) {
        v[0] = 0;
    }
    if (!strcmp(v, "off")) g_cfg.mode = MTFMP_OFF;
    else if (has_env_mode && !strcmp(v, "trace")) g_cfg.mode = MTFMP_TRACE;

    if (cfg_setting("net", "MTFMP_NET", v, sizeof v)) g_cfg.net = atoi(v) != 0;
    if (cfg_setting("verbose", "MTFMP_VERBOSE", v, sizeof v)) g_cfg.verbose = atoi(v) != 0;
    if (cfg_setting("debug", "MTFMP_DEBUG", v, sizeof v) && atoi(v)) g_cfg.verbose = 1;

    snprintf(g_cfg.server, sizeof g_cfg.server, "127.0.0.1");
    g_cfg.port = 8905;

    char env_srv[512] = "";
    g_cfg.server_set = plat_getenv("MTFMP_SERVER", env_srv, sizeof env_srv) && env_srv[0];
    if (cfg_setting("server", "MTFMP_SERVER", v, sizeof v) && v[0] && strcmp(v, "auto") != 0) {
        char *host = v;
        char *scheme = strstr(v, "://");
        if (scheme) {
            host = scheme + 3;
            host[strcspn(host, "/")] = 0;
        }
        char *colon = strrchr(host, ':');
        if (colon && strchr(host, ':') == colon) {
            *colon = 0;
            int p = atoi(colon + 1);
            if (!scheme && p > 0 && p < 65536) g_cfg.port = (uint16_t)p;
        }
        snprintf(g_cfg.server, sizeof g_cfg.server, "%s", host);
    }

    if (!cfg_setting("name", "MTFMP_NAME", g_cfg.name, sizeof g_cfg.name)) g_cfg.name[0] = 0;

    g_cfg.slot = 1;
    const char *inst = (g_api && MTF_PLUGIN_HAS(g_api, cfg_get) && g_api->cfg_get) ? g_api->cfg_get("MTF_INSTANCE") : NULL;
    if (cfg_setting("slot", "MTFMP_PLAYER", v, sizeof v)) g_cfg.slot = atoi(v) == 2 ? 2 : 1;
    else if (inst && *inst) g_cfg.slot = atoi(inst) == 2 ? 2 : 1;

    if (!cfg_setting("ticket", "MTFMP_TICKET", g_cfg.ticket, sizeof g_cfg.ticket)) g_cfg.ticket[0] = 0;
    if (!cfg_setting("ca", "MTFMP_CA", g_cfg.ca_file, sizeof g_cfg.ca_file) || !g_cfg.ca_file[0]) {
        snprintf(g_cfg.ca_file, sizeof g_cfg.ca_file, "%s/lobby-ca.pem",
                 (g_api && g_api->mod_dir && *g_api->mod_dir) ? g_api->mod_dir : ".");
    }
}
