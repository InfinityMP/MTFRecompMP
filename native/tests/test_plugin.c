// MTFRecompMP tests without the game: exercises mtf_plugin_init against a fake MtfPluginApi table plus mod-core glue.
#include "mod.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

const char *npln_tr(const char *key, const char *en);
int mtf_plugin_init(const MtfPluginApi *api, uint32_t api_version, const char **message);

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static int g_logs;
static void (*g_loaded_cb)(void *);
static void *g_loaded_user;
static MtfModuleLoadedFn g_mod_cb;
static void *g_mod_user;
static void (*g_exit_cb)(void *);
static void *g_exit_user;

static void fake_log(const char *fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_logs++;
}

static uint64_t fake_guest_symbol(const char *name) { (void)name; return 0; }
static uint64_t fake_module_base(const char *name) {
    if (name && !strcmp(name, "main")) return 0x7000000000ull;
    if (name && !strcmp(name, "sdk")) return 0x7000e00000ull;
    return 0;
}
static int fake_override_symbol(const char *name, MtfGuestFn fn) { (void)name; (void)fn; return 1; }
static int fake_override_address(uint64_t addr, MtfGuestFn fn) { (void)addr; (void)fn; return 1; }
static void fake_on_game_loaded(void (*cb)(void *), void *user) { g_loaded_cb = cb; g_loaded_user = user; }
static int fake_on_module_loaded(MtfModuleLoadedFn cb, void *user) { g_mod_cb = cb; g_mod_user = user; return 1; }
static uint64_t fake_call(MtfCpu *c, uint64_t fn, int n, ...) { (void)c; (void)fn; (void)n; return 0; }
static uint64_t fake_call_original(MtfCpu *c) { (void)c; return 0; }
static int fake_on_exit(void (*cb)(void *), void *user) { g_exit_cb = cb; g_exit_user = user; return 1; }

static MtfPluginApi make_fake_api(const char *game_version) {
    MtfPluginApi api;
    memset(&api, 0, sizeof api);
    api.size = sizeof api;
    api.version = MTF_PLUGIN_API_VERSION;
    api.port_version = "0.1.0-test";
    api.game_version = game_version;
    api.game_id = "test";
    api.mod_dir = ".";
    api.mod_name = "mtfmp";
    api.language = "en";
    api.log = fake_log;
    api.guest_symbol = fake_guest_symbol;
    api.module_base = fake_module_base;
    api.override_symbol = fake_override_symbol;
    api.override_address = fake_override_address;
    api.on_game_loaded = fake_on_game_loaded;
    api.on_module_loaded = fake_on_module_loaded;
    api.call = fake_call;
    api.call_original = fake_call_original;
    api.on_exit = fake_on_exit;
    return api;
}

int main(void) {
    // 1. Translation & format-specifier guard.
    CHECK(mod_same_conversions("%d players", "%d joueurs"));
    CHECK(!mod_same_conversions("%s players", "%d players"));
    CHECK(strcmp(npln_tr("account.title", "Account"), "Account") == 0);

    // 2. Decline on missing/old API.
    const char *msg = NULL;
    MtfPluginApi bad_api = make_fake_api("1.1.1");
    CHECK(mtf_plugin_init(NULL, 1, &msg) != 0 && msg != NULL);
    msg = NULL;
    CHECK(mtf_plugin_init(&bad_api, 0, &msg) != 0 && msg != NULL);

    // 3. Decline cleanly on unsupported game version.
    MtfPluginApi wrong_ver = make_fake_api("1.0.0");
    msg = NULL;
    CHECK(mtf_plugin_init(&wrong_ver, MTF_PLUGIN_API_VERSION, &msg) != 0 && msg != NULL);
    CHECK(strstr(msg, "1.1.1") != NULL);

    // 4. Accept supported build 1.1.1 and exercise lifecycle callbacks.
    MtfPluginApi ok_api = make_fake_api("1.1.1");
    msg = NULL;
    g_logs = 0;
    g_loaded_cb = NULL;
    g_mod_cb = NULL;
    g_exit_cb = NULL;
    CHECK(mtf_plugin_init(&ok_api, MTF_PLUGIN_API_VERSION, &msg) == 0);
    CHECK(g_api == &ok_api);
    CHECK(g_loaded_cb != NULL && g_mod_cb != NULL && g_exit_cb != NULL);
    g_loaded_cb(g_loaded_user);
    g_mod_cb("nro", 0x7001e00000ull, 0x1800000ull, g_mod_user);
    g_exit_cb(g_exit_user);
    CHECK(g_logs >= 4);

    if (failures) return 1;
    puts("mtfmp tests: ok");
    return 0;
}
