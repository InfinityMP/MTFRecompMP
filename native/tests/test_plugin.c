// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// MTFRecompMP Phase 4 tests: exercises mtf_plugin_init, hostmap, fiber, netsock, online redirect, seat client
// (against fake_seat.py + seat_with_ca.py), and UI registration/build against fakes without needing a game dump.
#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#endif

#include "mod.h"
#include "plat.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Test seams exported under -DMTFMP_TESTING
int mtf_plugin_init(const MtfPluginApi *api, uint32_t api_version, const char **message);
MtfGuestFn netsock_test_lookup(const char *sym);
void netsock_test_reset(void);
extern char netsock_test_node[256];
extern char netsock_test_service[32];
MtfGuestFn online_test_lookup(const char *sym);
void online_test_reset(void);

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// ---- Fake MtfPluginApi + MtfUiApi
static int g_logs;
static int g_away_calls;
static int g_back_calls;
static int g_fiber_calls;
static int g_orig_calls;
static int g_thaw_calls;
static int g_alloc_calls;
static int g_free_calls;
static void (*g_loaded_cb)(void *);
static void *g_loaded_user;
static MtfModuleLoadedFn g_mod_cb;
static void *g_mod_user;
static void (*g_frame_cb)(MtfCpu *, uint64_t, void *);
static void *g_frame_user;
static void (*g_exit_cb)(void *);
static void *g_exit_user;

static struct { char k[64], v[1024]; } g_settings[32];
static int g_nsettings;
static struct { char name[128]; MtfGuestFn fn; } g_overrides[512];
static int g_noverrides;

static char g_tmp_dir[512];

static void fake_log(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_logs++;
}

static const char *fake_cfg_get(const char *name) {
    if (name && !strcmp(name, "MTF_PROFILE_DIR")) return g_tmp_dir;
    return NULL;
}

static uint64_t fake_guest_symbol(const char *name) { (void)name; return 0; }
static uint64_t fake_module_base(const char *name) {
    if (name && !strcmp(name, "main")) return 0x7000000000ull;
    if (name && !strcmp(name, "sdk")) return 0x7000e00000ull;
    return 0;
}

static int fake_override_symbol(const char *name, MtfGuestFn fn) {
    for (int i = 0; i < g_noverrides; i++) {
        if (!strcmp(g_overrides[i].name, name)) {
            g_overrides[i].fn = fn;
            return 1;
        }
    }
    if (g_noverrides < 512) {
        snprintf(g_overrides[g_noverrides].name, sizeof g_overrides[0].name, "%s", name);
        g_overrides[g_noverrides].fn = fn;
        g_noverrides++;
    }
    return 1;
}

static MtfGuestFn find_override(const char *name) {
    for (int i = g_noverrides - 1; i >= 0; i--) {
        if (!strcmp(g_overrides[i].name, name)) return g_overrides[i].fn;
    }
    return NULL;
}

static int g_stock_calls;
static void fake_stock_fn(MtfCpu *c) {
    g_stock_calls++;
    c->x[0] = 0x2A2u;
}

static MtfGuestFn fake_stock(const char *name) {
    (void)name;
    return fake_stock_fn;
}

static int fake_override_address(uint64_t addr, MtfGuestFn fn) { (void)addr; (void)fn; return 1; }
static void fake_on_game_loaded(void (*cb)(void *), void *user) { g_loaded_cb = cb; g_loaded_user = user; }
static int fake_on_module_loaded(MtfModuleLoadedFn cb, void *user) { g_mod_cb = cb; g_mod_user = user; return 1; }
static uint64_t fake_call(MtfCpu *c, uint64_t fn, int n, ...) { (void)c; (void)fn; (void)n; return 0; }
static uint64_t fake_call_original(MtfCpu *c) { (void)c; g_orig_calls++; return 0x1234; }

static MtfCpu g_cpu;
static MtfCpu *fake_current_cpu(void) { return &g_cpu; }
static int fake_core_away(void) { g_away_calls++; return 1; }
static void fake_core_back(int *away) { if (away && *away) { g_back_calls++; *away = 0; } }
static int fake_vreg_get(const MtfCpu *c, int n, void *out16) { (void)c; (void)n; (void)out16; return 1; }
static int fake_vreg_set(MtfCpu *c, int n, const void *in16) { (void)c; (void)n; (void)in16; return 1; }
static int fake_fiber_to_thread(MtfCpu *c) { (void)c; g_fiber_calls++; return 1; }

static uint64_t fake_guest_alloc(size_t size) {
    g_alloc_calls++;
    return (uint64_t)(uintptr_t)calloc(1, size ? size : 1);
}
static void fake_guest_free(uint64_t addr) {
    g_free_calls++;
    free((void *)(uintptr_t)addr);
}
static void fake_mem_thaw(uint64_t addr, size_t size) { (void)addr; (void)size; g_thaw_calls++; }
static void fake_notice(const char *utf8, int seconds) { (void)utf8; (void)seconds; }
static void fake_menu_open(int open) { (void)open; }
static int fake_on_guest_frame(void (*cb)(MtfCpu *, uint64_t, void *), void *user) {
    g_frame_cb = cb;
    g_frame_user = user;
    return 1;
}
static int fake_on_exit(void (*cb)(void *), void *user) { g_exit_cb = cb; g_exit_user = user; return 1; }

static int fake_setting_get(const char *k, char *out, size_t cap) {
    for (int i = 0; i < g_nsettings; i++) {
        if (!strcmp(g_settings[i].k, k)) {
            snprintf(out, cap, "%s", g_settings[i].v);
            return out[0] != 0;
        }
    }
    out[0] = 0;
    return 0;
}

static int fake_setting_set(const char *k, const char *v) {
    for (int i = 0; i < g_nsettings; i++) {
        if (!strcmp(g_settings[i].k, k)) {
            snprintf(g_settings[i].v, sizeof g_settings[0].v, "%s", v ? v : "");
            return 1;
        }
    }
    if (g_nsettings < 32) {
        snprintf(g_settings[g_nsettings].k, sizeof g_settings[0].k, "%s", k);
        snprintf(g_settings[g_nsettings].v, sizeof g_settings[0].v, "%s", v ? v : "");
        g_nsettings++;
        return 1;
    }
    return 0;
}

// ---- Fake MtfUiApi & MtfUiBuilder
static int g_ui_pages, g_ui_navs, g_ui_tabs, g_ui_headings;
static MtfUiBuildFn g_account_build_fn;
static void *g_account_build_user;
static void (*g_ui_close_cb)(void *);
static void *g_ui_close_user;

static int ui_setting_get(void *ctx, const char *k, char *o, size_t c) { (void)ctx; return fake_setting_get(k, o, c); }
static int ui_setting_set(void *ctx, const char *k, const char *v) { (void)ctx; return fake_setting_set(k, v); }
static int ui_page(void *ctx, const MtfUiPage *p) { (void)ctx; (void)p; g_ui_pages++; return 1; }
static int ui_nav_item(void *ctx, const MtfUiNavItem *item) {
    (void)ctx;
    g_ui_navs++;
    if (item && item->id && !strcmp(item->id, "account") && item->build) {
        g_account_build_fn = item->build;
        g_account_build_user = item->user;
    }
    return 1;
}
static int ui_tab(void *ctx, const MtfUiTab *t) { (void)ctx; (void)t; g_ui_tabs++; return 1; }
static void fake_ui_invalidate(void *ctx) { (void)ctx; }
static int ui_open(void *ctx, const char *id) { (void)ctx; (void)id; return 1; }
static int ui_open_entry(void *ctx, const char *p, const char *e) { (void)ctx; (void)p; (void)e; return 1; }
static void ui_on_close(void *ctx, void (*cb)(void *), void *user) { (void)ctx; g_ui_close_cb = cb; g_ui_close_user = user; }
static int ui_data_dir(void *ctx, char *out, size_t cap) {
    (void)ctx;
    snprintf(out, cap, "%s/data", g_tmp_dir);
    plat_mkdirs(out);
    return 1;
}
static int ui_doc_set(void *ctx, const char *id, const char *utf8, size_t len) { (void)ctx; (void)id; (void)utf8; (void)len; return 1; }
static const char *ui_text(void *ctx, const char *k, const char *en) { (void)ctx; (void)k; return en; }
static size_t ui_format(void *ctx, const char *k, const char *en, const char *const *n, const char *const *v,
                        int cnt, char *out, size_t cap) {
    (void)ctx; (void)k; (void)n; (void)v; (void)cnt;
    snprintf(out, cap, "%s", en ? en : "");
    return strlen(out);
}
static int ui_clipboard(void *ctx, const char *utf8) { (void)ctx; (void)utf8; return 1; }

static MtfUiApi g_fake_ui = {
    .size = sizeof g_fake_ui,
    .version = MTF_UI_VERSION,
    .host = MTF_UI_HOST_GAME,
    .setting_get = ui_setting_get,
    .setting_set = ui_setting_set,
    .page = ui_page,
    .nav_item = ui_nav_item,
    .tab = ui_tab,
    .invalidate = fake_ui_invalidate,
    .open = ui_open,
    .on_close = ui_on_close,
    .data_dir = ui_data_dir,
    .clipboard_set = ui_clipboard,
    .document_set = ui_doc_set,
    .text = ui_text,
    .format = ui_format,
    .open_entry = ui_open_entry,
};

static void b_section(const MtfUiBuilder *b, const char *t) { (void)b; (void)t; }
static void b_text(const MtfUiBuilder *b, uint32_t tone, const char *t) { (void)b; (void)tone; (void)t; }
static void b_busy(const MtfUiBuilder *b, const char *t) { (void)b; (void)t; }
static void b_spacer(const MtfUiBuilder *b, float h) { (void)b; (void)h; }
static void b_disabled(const MtfUiBuilder *b, int on) { (void)b; (void)on; }
static int b_toggle(const MtfUiBuilder *b, const char *id, const char *l, const char *d, int *on) { (void)b; (void)id; (void)l; (void)d; (void)on; return 0; }
static int b_choice(const MtfUiBuilder *b, const char *id, const char *l, const char *d, const char *const *n, int cnt, int *cur) { (void)b; (void)id; (void)l; (void)d; (void)n; (void)cnt; (void)cur; return 0; }
static int b_text2(const MtfUiBuilder *b, const char *id, const char *l, const char *h, char *buf, int cap, const MtfUiTextRule *r) { (void)b; (void)id; (void)l; (void)h; (void)buf; (void)cap; (void)r; return 0; }
static int b_action(const MtfUiBuilder *b, const char *id, const char *l, const char *v, const char *d) { (void)b; (void)id; (void)l; (void)v; (void)d; return 0; }
static int b_button(const MtfUiBuilder *b, const char *id, const char *l, uint32_t s) { (void)b; (void)id; (void)l; (void)s; return 0; }
static int b_card(const MtfUiBuilder *b, const char *id, const char *t, const char *txt, const MtfUiIcon *ic, uint32_t tone) { (void)b; (void)id; (void)t; (void)txt; (void)ic; (void)tone; return 0; }
static void b_lbegin(const MtfUiBuilder *b, const char *id, const char *e) { (void)b; (void)id; (void)e; }
static int b_litem(const MtfUiBuilder *b, const char *id, const char *t, const char *det, const MtfUiIcon *ic, int32_t bg, const char *const *a, int n) { (void)b; (void)id; (void)t; (void)det; (void)ic; (void)bg; (void)a; (void)n; return 0; }
static int b_litem2(const MtfUiBuilder *b, const MtfUiListItem *it) { (void)b; (void)it; return 0; }
static void b_lend(const MtfUiBuilder *b) { (void)b; }
static void b_progress(const MtfUiBuilder *b, const char *l, float f, const char *t, uint32_t tone) { (void)b; (void)l; (void)f; (void)t; (void)tone; }
static int b_ask(const MtfUiBuilder *b, const char *id, const char *t, const char *txt, const char *const *a, int n, uint32_t s) { (void)b; (void)id; (void)t; (void)txt; (void)a; (void)n; (void)s; return 0; }
static void b_doc(const MtfUiBuilder *b, const char *id) { (void)b; (void)id; }
static const char *b_tr(const MtfUiBuilder *b, const char *k, const char *en) { (void)b; (void)k; return en; }
static const char *b_trf(const MtfUiBuilder *b, const char *k, const char *en, const char *const *n, const char *const *v, int cnt) { (void)b; (void)k; (void)n; (void)v; (void)cnt; return en; }
static void b_col(const MtfUiBuilder *b, const MtfUiColumn *c) { (void)b; (void)c; }
static void b_cols_end(const MtfUiBuilder *b) { (void)b; }
static void b_heading(const MtfUiBuilder *b, const char *t) { (void)b; (void)t; g_ui_headings++; }

static MtfUiBuilder g_fake_builder = {
    .size = sizeof g_fake_builder,
    .host = MTF_UI_HOST_GAME,
    .scale = 1.0f,
    .opened = 1,
    .language = "en",
    .profile_name = "TestProfile",
    .section = b_section,
    .text = b_text,
    .busy = b_busy,
    .spacer = b_spacer,
    .disabled = b_disabled,
    .row_toggle = b_toggle,
    .row_choice = b_choice,
    .row_action = b_action,
    .button = b_button,
    .card = b_card,
    .list_begin = b_lbegin,
    .list_item = b_litem,
    .list_end = b_lend,
    .list_item2 = b_litem2,
    .row_text2 = b_text2,
    .progress = b_progress,
    .ask = b_ask,
    .document = b_doc,
    .tr = b_tr,
    .trf = b_trf,
    .column = b_col,
    .columns_end = b_cols_end,
    .heading = b_heading,
};

static const void *fake_extension(const char *name, uint32_t version) {
    if (name && !strcmp(name, MTF_UI_EXT_NAME) && version == MTF_UI_VERSION) return &g_fake_ui;
    return NULL;
}

static MtfPluginApi make_fake_api(const char *game_version) {
    MtfPluginApi api;
    memset(&api, 0, sizeof api);
    api.size = sizeof api;
    api.version = MTF_PLUGIN_API_VERSION;
    api.port_version = "0.1.0-test";
    api.game_version = game_version;
    api.game_id = "test";
    api.mod_dir = g_tmp_dir;
    api.mod_name = "mtfmp";
    api.language = "en";
    api.cfg_get = fake_cfg_get;
    api.log = fake_log;
    api.guest_symbol = fake_guest_symbol;
    api.module_base = fake_module_base;
    api.override_symbol = fake_override_symbol;
    api.stock = fake_stock;
    api.override_address = fake_override_address;
    api.on_game_loaded = fake_on_game_loaded;
    api.on_module_loaded = fake_on_module_loaded;
    api.call = fake_call;
    api.call_original = fake_call_original;
    api.current_cpu = fake_current_cpu;
    api.core_away = fake_core_away;
    api.core_back = fake_core_back;
    api.vreg_get = fake_vreg_get;
    api.vreg_set = fake_vreg_set;
    api.fiber_to_thread = fake_fiber_to_thread;
    api.guest_alloc = fake_guest_alloc;
    api.guest_free = fake_guest_free;
    api.mem_thaw = fake_mem_thaw;
    api.menu_open = fake_menu_open;
    api.notice = fake_notice;
    api.on_guest_frame = fake_on_guest_frame;
    api.on_exit = fake_on_exit;
    api.setting_get = fake_setting_get;
    api.setting_set = fake_setting_set;
    api.extension = fake_extension;
    return api;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <tmpdir> <seat_portfile>\n", argv[0]);
        return 2;
    }
    snprintf(g_tmp_dir, sizeof g_tmp_dir, "%s", argv[1]);
    FILE *pf = fopen(argv[2], "r");
    CHECK(pf != NULL);
    int seat_port = 0;
    if (pf) {
        CHECK(fscanf(pf, "%d", &seat_port) == 1 && seat_port > 0);
        fclose(pf);
    }

    // 1. i18n format-specifier guard + hostmap classifier
    CHECK(mod_same_conversions("%d players", "%d joueurs"));
    CHECK(!mod_same_conversions("%s players", "%d players"));
    CHECK(strcmp(npln_tr("account.title", "Account"), "Account") == 0);
    CHECK(hostmap_classify("127.0.0.1") == HOST_LITERAL);
    CHECK(hostmap_classify("t-abc.lp1.t.npln.srv.nintendo.net") == HOST_NPLN);
    CHECK(hostmap_classify("gamesync.npln.nintendo.net") == HOST_NPLN);
    CHECK(hostmap_classify("api.accounts.nintendo.com") == HOST_VENDOR);
    CHECK(hostmap_classify("turn.example.org") == HOST_OTHER);

    // 2. Clean decline checks
    const char *msg = NULL;
    MtfPluginApi bad_api = make_fake_api("1.1.1");
    CHECK(mtf_plugin_init(NULL, 1, &msg) != 0 && msg != NULL);
    msg = NULL;
    CHECK(mtf_plugin_init(&bad_api, 0, &msg) != 0 && msg != NULL);
    MtfPluginApi wrong_ver = make_fake_api("1.0.0");
    msg = NULL;
    CHECK(mtf_plugin_init(&wrong_ver, MTF_PLUGIN_API_VERSION, &msg) != 0 && msg && strstr(msg, "1.1.1"));

    // 3. Configure live fake seat server + gamertag via env and initialize plugin
    char seat_url[64];
    snprintf(seat_url, sizeof seat_url, "http://127.0.0.1:%d", seat_port);
    plat_setenv("MTFMP_SEAT", seat_url);
    plat_setenv("MTFMP_DIRECTORY", seat_url);
    plat_setenv("MTFMP_UPDATE_API", seat_url);
    plat_setenv("MTFMP_DATA_DIR", g_tmp_dir);
    plat_setenv("MTFMP_PIN_NAME", "MarioTest");
    plat_setenv("MTFMP_CONSENT18", "1");

    MtfPluginApi api = make_fake_api("1.1.1");
    CHECK(mtf_plugin_init(&api, MTF_PLUGIN_API_VERSION, &msg) == 0);
    CHECK(g_loaded_cb && g_mod_cb && g_frame_cb && g_exit_cb);
    g_loaded_cb(g_loaded_user);
    g_mod_cb("nro", 0x7001e00000ull, 0x1800000ull, g_mod_user);
    g_frame_cb(&g_cpu, 1, g_frame_user);

    // Verify critical MTF symbol hooks were registered
    CHECK(find_override("_ZN2nn4nifm22IsNetworkRequestOnHoldEv") != NULL);
    CHECK(find_override("_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE") != NULL);
    CHECK(find_override("_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj") != NULL);
    CHECK(find_override("_ZN2nn2os13SwitchToFiberEPNS0_9FiberTypeE") != NULL);
    CHECK(find_override("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_") != NULL);

    // 4. Seat registration + lobbyCa + ticket acquisition from fake_seat.py
    CHECK(seat_ticket_wait(5000) == 1);
    CHECK(g_cfg.ticket[0] != 0);

    // 5. Fiber SwitchToFiber(0) -> fiber_to_thread, non-zero -> call_original
    MtfGuestFn fn_fiber = find_override("_ZN2nn2os13SwitchToFiberEPNS0_9FiberTypeE");
    CHECK(fn_fiber != NULL);
    g_cpu.x[0] = 0;
    fn_fiber(&g_cpu);
    CHECK(g_fiber_calls == 1 && g_orig_calls == 0);
    g_cpu.x[0] = 0x7010001000ull;
    fn_fiber(&g_cpu);
    CHECK(g_orig_calls == 1 && g_cpu.x[0] == 0x1234);

    // 6. Online overrides: EnsureAccount, NSA ID, Ticket, BuiltInCertificates, Clock, ResolveEx
    MtfCpu c;
    memset(&c, 0, sizeof c);
    online_test_lookup("_ZN2nn7account36EnsureNetworkServiceAccountAvailableERKNS0_10UserHandleE")(&c);
    CHECK(c.x[0] == 0 && online_engaged());

    uint64_t nsa_id = 0;
    c.x[0] = (uint64_t)(uintptr_t)&nsa_id;
    online_test_lookup("_ZN2nn7account26GetNetworkServiceAccountIdEPNS0_23NetworkServiceAccountIdERKNS0_10UserHandleE")(&c);
    CHECK(c.x[0] == 0 && nsa_id != 0 && (nsa_id >> 63) == 0);

    uint64_t tok_len = 0;
    char tok_buf[512] = "";
    c.x[0] = (uint64_t)(uintptr_t)&tok_len;
    c.x[1] = (uint64_t)(uintptr_t)tok_buf;
    c.x[2] = sizeof tok_buf;
    online_test_lookup("_ZN2nn7account37LoadNetworkServiceAccountIdTokenCacheEPmPcmRKNS0_10UserHandleE")(&c);
    CHECK(c.x[0] == 0 && tok_len > 0 && !strcmp(tok_buf, g_cfg.ticket));

    uint32_t ca_sz = 0;
    c.x[0] = (uint64_t)(uintptr_t)&ca_sz;
    online_test_lookup("_ZN2nn3ssl14BuiltInManager28GetBuiltInCertificateBufSizeEPjPNS0_15CaCertificateIdEj")(&c);
    CHECK(c.x[0] == 0 && ca_sz == 24u + 12u);

    uint8_t cert_buf[64] = {0};
    uint64_t cert_out = 0;
    uint32_t cert_id = 1001;
    c.x[0] = (uint64_t)(uintptr_t)&cert_out;
    c.x[1] = (uint64_t)(uintptr_t)cert_buf;
    c.x[2] = sizeof cert_buf;
    c.x[3] = (uint64_t)(uintptr_t)&cert_id;
    c.x[4] = 1;
    online_test_lookup("_ZN2nn3ssl14BuiltInManager22GetBuiltInCertificatesEPPNS0_26BuiltInCertificateInfoBaseEPhjPNS0_15CaCertificateIdEj")(&c);
    CHECK(c.x[0] == 0 && cert_out == (uint64_t)(uintptr_t)cert_buf);
    CHECK(cert_buf[24] == 0x30 && cert_buf[28] == 0xCA && cert_buf[29] == 0xFE);

    online_test_lookup("_ZN2nn4time26StandardNetworkSystemClock20IsAccuracySufficientEv")(&c);
    CHECK(c.x[0] == 1);

    char src_fqdn[128] = "test.lp1.t.npln.srv.nintendo.net";
    char dst_fqdn[128] = "";
    c.x[0] = (uint64_t)(uintptr_t)dst_fqdn;
    c.x[1] = (uint64_t)(uintptr_t)src_fqdn;
    online_test_lookup("_ZN2nn3nsd9ResolveExEPNS0_4FqdnERKS1_")(&c);
    CHECK(c.x[0] == 0 && !strcmp(dst_fqdn, src_fqdn));

    // 7. netsock: GetAddrInfo NPLN redirect + vendor block + EventFd + Poll + loopback UDP + mem_thaw
    uint64_t ai_res = 0;
    c.x[0] = (uint64_t)(uintptr_t)"t-abc.lp1.t.npln.srv.nintendo.net";
    c.x[1] = (uint64_t)(uintptr_t)"443";
    c.x[2] = 0;
    c.x[3] = (uint64_t)(uintptr_t)&ai_res;
    netsock_test_lookup("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_")(&c);
    CHECK(c.x[0] == 0 && ai_res != 0);
    CHECK(!strcmp(netsock_test_node, "127.0.0.1"));
    c.x[0] = ai_res;
    netsock_test_lookup("_ZN2nn6socket12FreeAddrInfoEP8addrinfo")(&c);
    CHECK(g_alloc_calls >= 1 && g_free_calls >= 1);

    ai_res = 0;
    c.x[0] = (uint64_t)(uintptr_t)"api.accounts.nintendo.com";
    c.x[1] = (uint64_t)(uintptr_t)"443";
    c.x[2] = 0;
    c.x[3] = (uint64_t)(uintptr_t)&ai_res;
    netsock_test_lookup("_ZN2nn6socket11GetAddrInfoEPKcS2_PK8addrinfoPPS3_")(&c);
    CHECK(c.x[0] != 0 && ai_res == 0);

    c.x[0] = 0; c.x[1] = 0;
    netsock_test_lookup("_ZN2nn6socket7EventFdEmNS0_12EventFdFlagsE")(&c);
    int efd = (int)c.x[0];
    CHECK(efd >= 256);
    c.x[0] = (uint64_t)efd; c.x[1] = 1;
    netsock_test_lookup("_ZN2nn6socket12EventFdWriteEim")(&c);
    CHECK(c.x[0] == 0);

    typedef struct { int32_t fd; int16_t events, revents; } TestPoll;
    TestPoll pfd = {.fd = efd, .events = 1, .revents = 0};
    c.x[0] = (uint64_t)(uintptr_t)&pfd; c.x[1] = 1; c.x[2] = 100;
    netsock_test_lookup("_ZN2nn6socket4PollEP6pollfdmi")(&c);
    CHECK(c.x[0] == 1 && (pfd.revents & 1));

    uint64_t ev_val = 0;
    c.x[0] = (uint64_t)efd; c.x[1] = (uint64_t)(uintptr_t)&ev_val;
    netsock_test_lookup("_ZN2nn6socket11EventFdReadEiPm")(&c);
    CHECK(c.x[0] == 0 && ev_val == 1);
    c.x[0] = (uint64_t)efd;
    netsock_test_lookup("_ZN2nn6socket5CloseEi")(&c);
    CHECK(c.x[0] == 0);

    // Loopback UDP socket sendto -> poll -> recvfrom
    c.x[0] = 2; c.x[1] = 2; c.x[2] = 17;
    netsock_test_lookup("_ZN2nn6socket6SocketEiii")(&c);
    int usock = (int)c.x[0];
    CHECK(usock >= 256);
    uint8_t sa_bind[16] = {16, 2, 0, 0, 127, 0, 0, 1};
    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)sa_bind; c.x[2] = 16;
    netsock_test_lookup("_ZN2nn6socket4BindEiPK8sockaddrj")(&c);
    CHECK(c.x[0] == 0);
    uint8_t sa_self[16] = {0};
    uint32_t sa_self_len = sizeof sa_self;
    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)sa_self; c.x[2] = (uint64_t)(uintptr_t)&sa_self_len;
    netsock_test_lookup("getsockname")(&c);
    CHECK(c.x[0] == 0 && sa_self[4] == 127 && (sa_self[2] || sa_self[3]));

    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)"ping"; c.x[2] = 4; c.x[3] = 0;
    c.x[4] = (uint64_t)(uintptr_t)sa_self; c.x[5] = 16;
    netsock_test_lookup("_ZN2nn6socket6SendToEiPKvmiPK8sockaddrj")(&c);
    CHECK(c.x[0] == 4);

    pfd = (TestPoll){.fd = usock, .events = 1, .revents = 0};
    c.x[0] = (uint64_t)(uintptr_t)&pfd; c.x[1] = 1; c.x[2] = 500;
    netsock_test_lookup("_ZN2nn6socket4PollEP6pollfdmi")(&c);
    CHECK(c.x[0] == 1 && (pfd.revents & 1));

    char udp_rx[16] = "";
    uint8_t udp_from[16] = {0};
    uint32_t udp_from_len = sizeof udp_from;
    c.x[0] = (uint64_t)usock; c.x[1] = (uint64_t)(uintptr_t)udp_rx; c.x[2] = sizeof udp_rx; c.x[3] = 0;
    c.x[4] = (uint64_t)(uintptr_t)udp_from; c.x[5] = (uint64_t)(uintptr_t)&udp_from_len;
    netsock_test_lookup("_ZN2nn6socket8RecvFromEiPvmiP8sockaddrPj")(&c);
    CHECK(c.x[0] == 4 && !memcmp(udp_rx, "ping", 4) && g_thaw_calls > 0);
    c.x[0] = (uint64_t)usock;
    netsock_test_lookup("_ZN2nn6socket5CloseEi")(&c);

    // 8. UI registration, InfUi build, setting NULL deletion, and clean teardown
    CHECK(g_ui_pages >= 1 && g_ui_navs >= 5 && g_ui_tabs == 0);
    CHECK(g_fake_ui.setting_set(g_fake_ui.ctx, "temp_key", "val") == 1);
    CHECK(g_fake_ui.setting_set(g_fake_ui.ctx, "temp_key", NULL) == 1);
    CHECK(g_account_build_fn != NULL);
    if (g_account_build_fn) {
        g_account_build_fn(&g_fake_builder, g_account_build_user);
        CHECK(g_ui_headings >= 1);
    }
    CHECK(g_ui_close_cb != NULL);
    if (g_ui_close_cb) g_ui_close_cb(g_ui_close_user);

    g_exit_cb(g_exit_user);
    netsock_test_reset();
    online_test_reset();

    if (failures) return 1;
    puts("mtfmp Phase 4 tests: ok");
    return 0;
}
