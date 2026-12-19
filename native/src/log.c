// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Thread-safe logger writing <mod_dir>/mtfmp[-N].log (truncated on start, flushed per line) and,
// for mod_log, forwarding to mtf-recompiled's log.
#include "mod.h"
#include "plat.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PlatLock g_log_lock = PLAT_LOCK_INIT;
static FILE *g_log_file;
static atomic_int g_log_closed;

void mtfmp_log_open(void) {
    atomic_store(&g_log_closed, 0);
    plat_lock(&g_log_lock);
    if (!g_log_file && g_api && g_api->mod_dir && *g_api->mod_dir) {
        char path[1024];
        const char *inst = MTF_PLUGIN_HAS(g_api, cfg_get) && g_api->cfg_get ? g_api->cfg_get("MTF_INSTANCE") : NULL;
        int n = inst ? atoi(inst) : 0;
        if (n > 1) snprintf(path, sizeof path, "%s/mtfmp-%d.log", g_api->mod_dir, n);
        else snprintf(path, sizeof path, "%s/mtfmp.log", g_api->mod_dir);
        g_log_file = fopen(path, "w");
        if (g_log_file && g_api->log) g_api->log("mtfmp: logging to %s", path);
    }
    plat_unlock(&g_log_lock);
}

void mtfmp_log_close(void) {
    atomic_store(&g_log_closed, 1);
    plat_lock(&g_log_lock);
    if (g_log_file) {
        fclose(g_log_file);
        g_log_file = NULL;
    }
    plat_unlock(&g_log_lock);
}

static void vwrite(int to_runtime, const char *fmt, va_list ap) {
    if (atomic_load(&g_log_closed)) return;
    char line[2048];
    vsnprintf(line, sizeof line, fmt, ap);
    if (to_runtime) {
        if (g_api && g_api->log) g_api->log("%s", line);
        else fprintf(stderr, "[mtfmp] %s\n", line);
    }
    plat_lock(&g_log_lock);
    if (g_log_file) {
        uint64_t ticks = 0, ns = 0;
        if (g_api && MTF_PLUGIN_HAS(g_api, game_clock) && g_api->game_clock)
            g_api->game_clock(&ticks, &ns);
        fprintf(g_log_file, "[%10.3f] %s\n", (double)ns / 1e9, line);
        fflush(g_log_file);
    }
    plat_unlock(&g_log_lock);
}

void mod_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vwrite(1, fmt, ap);
    va_end(ap);
}

void mod_trace(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vwrite(0, fmt, ap);
    va_end(ap);
}
