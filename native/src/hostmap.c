// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Domain classifier for DNS resolution: separates NPLN endpoints (redirected to the chosen lobby) from vendor /
// platform domains (strictly refused) and host DNS / IPv4 literals.
#include "mod.h"

#include <ctype.h>
#include <string.h>

static int ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    if (n < m) return 0;
    for (size_t i = 0; i < m; i++) {
        if (tolower((unsigned char)s[n - m + i]) != suffix[i]) return 0;
    }
    return n == m || s[n - m - 1] == '.' || suffix[0] == '.';
}

static int is_ipv4(const char *s) {
    int parts = 0, digits = 0, value = 0;
    for (;; s++) {
        if (*s >= '0' && *s <= '9') {
            value = value * 10 + (*s - '0');
            if (++digits > 3 || value > 255) return 0;
        } else if (*s == '.' || *s == 0) {
            if (!digits) return 0;
            parts++;
            digits = value = 0;
            if (!*s) break;
        } else {
            return 0;
        }
    }
    return parts == 4;
}

HostKind hostmap_classify(const char *node) {
    if (!node || !*node) return HOST_OTHER;
    if (is_ipv4(node)) return HOST_LITERAL;
    if (ends_with(node, ".npln.srv.nintendo.net") || ends_with(node, "npln.nintendo.net") ||
        ends_with(node, ".n.n.srv.nintendo.net"))
        return HOST_NPLN;
    static const char *const kVendor[] = {
        "nintendo.net",
        "nintendo.com",
        "nintendo.co.jp",
        "nintendo-europe.com",
        "nintendowifi.net",
        "camelot.co.jp",
    };
    for (size_t i = 0; i < sizeof kVendor / sizeof kVendor[0]; i++) {
        if (ends_with(node, kVendor[i])) return HOST_VENDOR;
    }
    return HOST_OTHER;
}

const char *hostmap_kind_name(HostKind k) {
    switch (k) {
    case HOST_LITERAL: return "literal";
    case HOST_NPLN:    return "npln";
    case HOST_VENDOR:  return "vendor";
    default:           return "other";
    }
}
