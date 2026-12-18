// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Lightweight SDK network tracer: logs unclaimed network/friend/ssl calls and forwards cleanly to stock / original.
#include "mod.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *name;
    int noisy;
} TraceEntry;

static const TraceEntry kTrace[] = {
    {"_ZN2nn3ssl7Context6CreateENS1_10SslVersionE", 0},
    {"_ZN2nn3ssl7Context15ImportServerPkiEPmPKcjNS0_17CertificateFormatE", 0},
    {"_ZN2nn3ssl7Context15ImportClientPkiEPmPKcS4_jj", 0},
    {"_ZN2nn4pctl25TryBeginFreeCommunicationEb", 0},
    {"_ZN2nn4pctl20EndFreeCommunicationEv", 0},
    {"_ZN2nn2oe38SendServerMaintenanceOverlayNotificationEv", 0},
    {"_ZN2nn7friends12UserPresence6CommitEv", 1},
    {"_ZN2nn7friends21StartFriendInvitationERKNS_7account3UidEiRKNS0_35FriendInvitationGameModeDescriptionEPKvm", 0},
    {"_ZN2nn7friends16UpdateFriendInfoEPNS0_6FriendERKNS_7account3UidEPKNS3_23NetworkServiceAccountIdEi", 0},
    {"_ZN2nn7account40ShowLicenseRequirementsForNetworkServiceERKNS0_10UserHandleE", 0},
    {"nnsocketGetAddrInfo", 0},
    {"nnsocketSocket", 0},
    {"nnsocketConnect", 0},
    {"nnsocketBind", 0},
    {"nnsocketPoll", 1},
};
enum { N_TRACE = (int)(sizeof kTrace / sizeof kTrace[0]) };

static atomic_uint g_hits[N_TRACE];

static void trace_call(int idx, MtfCpu *c) {
    unsigned n = atomic_fetch_add(&g_hits[idx], 1) + 1;
    int show = g_cfg.verbose ? (!kTrace[idx].noisy || n <= 16 || !(n & 255u)) : (n <= 4);
    uint64_t x0 = c->x[0], x1 = c->x[1], lr = c->x[30];
    uint64_t r = 0;
    MtfGuestFn st = (g_api && MTF_PLUGIN_HAS(g_api, stock) && g_api->stock) ? g_api->stock(kTrace[idx].name) : NULL;
    if (st) {
        st(c);
        r = c->x[0];
    } else if (g_api && g_api->call_original) {
        r = g_api->call_original(c);
    }
    if (show) {
        mod_trace("trace: %s(x0=%#llx x1=%#llx) -> %#llx [lr=%#llx, #%u]",
                  kTrace[idx].name, (unsigned long long)x0, (unsigned long long)x1,
                  (unsigned long long)r, (unsigned long long)lr, n);
    }
}

#define T(i) static void tr##i(MtfCpu *c) { trace_call(i, c); }
T(0) T(1) T(2) T(3) T(4) T(5) T(6) T(7) T(8) T(9) T(10) T(11) T(12) T(13) T(14)
#undef T
static const MtfGuestFn kTraceFns[15] = {
    tr0, tr1, tr2, tr3, tr4, tr5, tr6, tr7, tr8, tr9, tr10, tr11, tr12, tr13, tr14,
};
_Static_assert(N_TRACE <= 15, "more nettrace entries than wrappers");

int nettrace_install(void) {
    int n = 0;
    for (int i = 0; i < N_TRACE; i++) {
        if ((g_cfg.mode == MTFMP_ONLINE && online_claims(kTrace[i].name)) || netsock_claims(kTrace[i].name))
            continue;
        if (g_api->override_symbol(kTrace[i].name, kTraceFns[i])) n++;
    }
    mod_log("nettrace: %d/%d hooks installed", n, N_TRACE);
    return n;
}
