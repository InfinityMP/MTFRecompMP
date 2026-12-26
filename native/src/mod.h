// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// MTFRecompMP: shared declarations across native/src.
#ifndef MTFMP_MOD_H
#define MTFMP_MOD_H

#include "mtf_plugin.h"
#include "mtf_ui.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// Supported Mario Tennis Fever build (Update 1.1.1, v327680).
#define MTFMP_GAME_VERSION "1.1.1"

#ifndef MTFMP_VERSION
#define MTFMP_VERSION "dev"
#endif

typedef enum {
    MTFMP_OFF = 0,
    MTFMP_TRACE = 1,
    MTFMP_ONLINE = 2,
} MtfmpMode;

typedef struct MtfmpConfig {
    MtfmpMode mode;
    int net;                // trace mode: also enable host sockets (online mode always enables them)
    int verbose;            // log high-volume traced calls without rate limiting
    char server[256];       // lobby host / IP override
    int server_set;         // 1 when MTFMP_SERVER env var forced a direct dev lobby
    uint16_t port;          // lobby TLS port (default 8905)
    uint16_t nat_port;      // lobby UDP port for NAT checks, from the seat server's status (0: the stock 10025)
    char name[33];          // nn::account::Nickname override (char[33])
    int slot;               // 1 or 2: local dev player slot (from MTFMP_PLAYER / slot / MTF_INSTANCE)
    char ticket[1024];      // lobby seat ticket handed to nn::account::LoadNetworkServiceAccountIdTokenCache
    char ca_file[512];      // optional CA file override (default <mod_dir>/lobby-ca.pem)
} MtfmpConfig;

extern const MtfPluginApi *g_api;
extern MtfmpConfig g_cfg;

// Runtime feature checks (size-based for forward compatibility).
static inline int mtfmp_api_has_guest(void) {
    return g_api &&
           MTF_PLUGIN_HAS(g_api, current_cpu) && g_api->current_cpu &&
           MTF_PLUGIN_HAS(g_api, core_away) && g_api->core_away &&
           MTF_PLUGIN_HAS(g_api, core_back) && g_api->core_back &&
           MTF_PLUGIN_HAS(g_api, vreg_get) && g_api->vreg_get &&
           MTF_PLUGIN_HAS(g_api, vreg_set) && g_api->vreg_set &&
           MTF_PLUGIN_HAS(g_api, fiber_to_thread) && g_api->fiber_to_thread &&
           MTF_PLUGIN_HAS(g_api, guest_alloc) && g_api->guest_alloc &&
           MTF_PLUGIN_HAS(g_api, guest_free) && g_api->guest_free &&
           MTF_PLUGIN_HAS(g_api, mem_thaw) && g_api->mem_thaw;
}

static inline int mtfmp_core_away(void) {
    if (g_api && MTF_PLUGIN_HAS(g_api, current_cpu) && g_api->current_cpu &&
        MTF_PLUGIN_HAS(g_api, core_away) && g_api->core_away && g_api->current_cpu())
        return g_api->core_away();
    return 0;
}

static inline void mtfmp_core_back(int *away) {
    if (away && *away && g_api && MTF_PLUGIN_HAS(g_api, core_back) && g_api->core_back)
        g_api->core_back(away);
}

static inline void mtfmp_mem_thaw(uint64_t addr, size_t size) {
    if (addr && size && g_api && MTF_PLUGIN_HAS(g_api, mem_thaw) && g_api->mem_thaw)
        g_api->mem_thaw(addr, size);
}

// AAPCS64 argument & return helpers.
static inline uint64_t arg_x(const MtfCpu *c, int i) { return c->x[i]; }
static inline void *arg_p(const MtfCpu *c, int i) { return c->x[i] ? mtf_guest_ptr(c->x[i]) : NULL; }
static inline void ret_x(MtfCpu *c, uint64_t v) { c->x[0] = v; }

// plugin.c
uint64_t mtfmp_sym(const char *name);

// config.c
void mtfmp_config_load(void);
const char *mtfmp_mode_name(MtfmpMode m);

// log.c
void mtfmp_log_open(void);
void mtfmp_log_close(void);
void mod_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void mod_trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// core_host.c
int mod_same_conversions(const char *text, const char *en);
void mtfmp_core_log(void *ctx, const char *line);

// i18n.c
#define K(key, en) key, en
#define K_EN(key, en) en
typedef struct MtfmpText { const char *key, *en; } MtfmpText;
void i18n_start(void);
void i18n_closed(void);
const char *mod_tr(const char *key, const char *en);
const char *mtfmp_tr(const MtfUiBuilder *b, const char *key, const char *en);
size_t mtfmp_trfv(const MtfUiBuilder *b, char *out, size_t cap, const char *key, const char *en, va_list ap);
size_t mtfmp_trf(const MtfUiBuilder *b, char *out, size_t cap, const char *key, const char *en, ...)
    __attribute__((sentinel));
void mtfmp_notice(int seconds, const char *key, const char *en, ...) __attribute__((sentinel));
const char *mtfmp_num(char *buf, size_t cap, long long value);

// ui.c
int ui_start(void);
const MtfUiApi *ui_api(void);
int ui_open_online(void);
void ui_close(void);
void ui_invalidate(void);
uint64_t ui_seen(void);
void ui_open_url(const char *url);
void ui_friends_waiting(int n);   // requests and invitations: the number on the Friends entry

// hostmap.c
typedef enum {
    HOST_LITERAL,     // IPv4 literal: used directly
    HOST_NPLN,        // NPLN endpoints: redirected to the chosen server's lobby
    HOST_VENDOR,      // Official platform / studio domains: refused
    HOST_OTHER,       // Host DNS (e.g. ICE / TURN candidate hostname)
} HostKind;
HostKind hostmap_classify(const char *node);
const char *hostmap_kind_name(HostKind k);

// fiber.c
int fiber_install(void);

// seat.c
int seat_start(void);
void seat_stop(void);
void seat_exit(void);
int seat_apply(void);           // the settings or the account changed: 1 a new seat is asked for, 0 nothing to do, -1 not now
int seat_ticket_wait(int ms);
int seat_gamertag(char *out, size_t cap);
enum { SEAT_NONE, SEAT_WAITING, SEAT_SEATED, SEAT_REFUSED, SEAT_NO_PLAYER };   // NO_PLAYER: nobody is signed in
int seat_status(char *base, size_t bcap, char *name, size_t ncap, char *why, size_t wcap);
enum { SEAT_KIND_UNKNOWN, SEAT_KIND_INFINITY, SEAT_KIND_OWN };   // whose accounts the server in use takes
int seat_kind(void);

// netsock.c
int netsock_install(void);
int netsock_claims(const char *name);

// online.c
int online_install(void);
int online_claims(const char *name);
int online_set_lobby(const char *host, uint16_t port);
int online_lobby(char *host, size_t host_cap, char *port, size_t port_cap);
int online_lobby_fixed(void);
int online_set_ca(const char *pem);
int online_sign_in_held(void);
int online_engaged(void);
void online_on_frame(void);

// nettrace.c
int nettrace_install(void);

#endif
