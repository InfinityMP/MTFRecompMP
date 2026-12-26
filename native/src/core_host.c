// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Two helpers for the code that the mod takes from elsewhere: its log, and whether a translation has the same % parts as
// the English text.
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

void mtfmp_core_log(void *ctx, const char *line) {
    (void)ctx;
    if (line) mod_log("%s", line);
}
