// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// nn::os::SwitchToFiber(nullptr): return from the current fiber back to the thread's base context via
// mtf-recompiled's fiber_to_thread API (needed by nn::async / NPLN tasks).
#include "mod.h"

#define SWITCH_SYM "_ZN2nn2os13SwitchToFiberEPNS0_9FiberTypeE"

static void ov_switch_to_fiber(MtfCpu *c) {
    if (arg_x(c, 0)) {
        ret_x(c, g_api->call_original(c));
        return;
    }
    if (MTF_PLUGIN_HAS(g_api, fiber_to_thread) && g_api->fiber_to_thread) {
        if (g_api->fiber_to_thread(c)) {
            ret_x(c, 0);
            return;
        }
    }
    mod_log("fiber: SwitchToFiber(0) could not return to thread base context");
    ret_x(c, g_api->call_original(c));
}

int fiber_install(void) {
    if (!g_api->override_symbol(SWITCH_SYM, ov_switch_to_fiber)) {
        mod_log("fiber: override of %s refused", SWITCH_SYM);
        return 0;
    }
    return 1;
}
