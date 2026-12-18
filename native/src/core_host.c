// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// MTFRecompMP's side of the NPLN mod core (npln/mod-core): the symbols it leaves to the mod.
//   - npln_tr(key, English): looks up "npln." + key in the mod's catalogs, checking printf conversions first.
//   - mtfmp_core_log: OnlineHost.log target forwarding mod-core lines into mtfmp.log.
#include "mod.h"

#include <stdio.h>
#include <string.h>

static const char *conversion(const char *s, size_t *len) {
    while ((s = strchr(s, '%')) != NULL) {
        if (s[1] == '%') {
            s += 2;
            continue;
        }
        size_t n = 1 + strspn(s + 1, "-+ #0123456789.hlzjt");
        *len = s[n] ? n + 1 : n;
        return s;
    }
    return NULL;
}

int mod_same_conversions(const char *text, const char *en) {
    for (;;) {
        size_t a = 0, b = 0;
        text = conversion(text, &a), en = conversion(en, &b);
        if (!text || !en) return !text && !en;
        if (a != b || strncmp(text, en, a)) return 0;
        text += a, en += b;
    }
}

const char *npln_tr(const char *key, const char *en) {
    char full[64];
    if (!key || (size_t)snprintf(full, sizeof full, "npln.%s", key) >= sizeof full) return en;
    const char *text = mod_tr(full, en);
    return text && (text == en || mod_same_conversions(text, en)) ? text : en;
}

void mtfmp_core_log(void *ctx, const char *line) {
    (void)ctx;
    if (line) mod_log("%s", line);
}
