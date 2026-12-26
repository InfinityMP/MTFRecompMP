// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// MTFRecompMP's UI pages inside mtf-recompiled's F1 menu (extension "ui", v1): Account and Friends (ui_online.c), Updates
// and Report a bug (over infinity-sdk/parts), Debug mode and About.
#include "net.h"
#include "ui_text.h"

#include "infinity_report.h"
#include "infinity_update.h"
#include "plat.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE_OPTIONS "options"
static _Atomic(const MtfUiApi *) g_ui;
static _Atomic int g_friend_reqs = -1;
static _Atomic int g_nav_ready;
static atomic_ullong g_ui_shown_at;

const MtfUiApi *ui_api(void) { return atomic_load(&g_ui); }
uint64_t ui_seen(void) { return atomic_load(&g_ui_shown_at); }

void ui_invalidate(void) {
    const MtfUiApi *ui = ui_api();
    if (ui && ui->invalidate) ui->invalidate(ui->ctx);
}

static int ui_clipboard_set(const char *text) {
    const MtfUiApi *ui = ui_api();
    if (ui && MTF_UI_HAS(ui, MtfUiApi, clipboard_set) && ui->clipboard_set && text && ui->clipboard_set(ui->ctx, text))
        return 1;
    return text ? plat_clipboard_set(text) : 0;
}

void ui_open_url(const char *url) {
    const MtfUiApi *ui = ui_api();
    if (ui && MTF_UI_HAS(ui, MtfUiApi, open_url) && ui->open_url && url) {
        ui->open_url(ui->ctx, url);
        return;
    }
    if (url && plat_open_url(url)) return;
    if (url) mod_log("ui: open %s", url);
}

int ui_open_online(void) {
    const MtfUiApi *ui = ui_api();
    if (!ui) return 0;
    if (g_api && MTF_PLUGIN_HAS(g_api, menu_open) && g_api->menu_open) g_api->menu_open(1);
    if (MTF_UI_HAS(ui, MtfUiApi, open_entry) && ui->open_entry && ui->open_entry(ui->ctx, PAGE_OPTIONS, "account"))
        return 1;
    if (ui->open) return ui->open(ui->ctx, PAGE_OPTIONS);
    return 0;
}

void ui_close(void) {
    const MtfUiApi *ui = ui_api();
    if (ui && MTF_UI_HAS(ui, MtfUiApi, popup) && ui->popup) ui->popup(ui->ctx, NULL);
    if (g_api && MTF_PLUGIN_HAS(g_api, menu_open) && g_api->menu_open) g_api->menu_open(0);
}

// ---- Pages -----------------------------------------------------------------------------------------------------------
static void account_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, list_end) + sizeof b->list_end) return;
    atomic_store(&g_ui_shown_at, plat_ms());
    ui_online_pages(b, 0);
}

static void friends_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, list_end) + sizeof b->list_end) return;
    ui_online_pages(b, 1);
}

void ui_friends_waiting(int n) {
    const MtfUiApi *ui = ui_api();
    if (!ui || !atomic_load(&g_nav_ready) || n == atomic_exchange(&g_friend_reqs, n)) return;
    static const MtfmpText label = {K("mtfmp.nav.friends", "Friends")};
    MtfUiNavItem e = {
        .size = sizeof e, .page = PAGE_OPTIONS, .id = "friends",
        .label = label.en, .badge = n, .order = 1, .label_key = label.key,
    };
    if (ui->nav_item) ui->nav_item(ui->ctx, &e);
}
static void updates_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, button) + sizeof b->button) return;
    InfinityUpdate v = {.size = sizeof v};
    static int asking;
    if (b->opened) asking = 0;
    infinity_update_state(&v);

    b->section(b, T(K("mtfmp.nav.updates", "Updates")));
    SAY(MTF_UI_TONE_NORMAL, K("mtfmp.update.version", "MTFRecompMP {version}"),
        "version", v.current[0] ? v.current : MTFMP_VERSION);

    const char *channels[2] = {
        T(K("mtfmp.update.stable", "Stable")),
        T(K("mtfmp.update.alpha", "Alpha (release candidates too)")),
    };
    int channel = v.trials != 0;
    if (b->row_choice(b, "upd.channel", T(K("mtfmp.update.channel", "Channel")),
                      T(K("mtfmp.update.channel_desc", "Alpha also checks pre-release versions.")),
                      channels, 2, &channel))
    {
        own_setting_set("update_channel", channel == 1 ? "alpha" : "stable");
        infinity_update_trials(channel == 1);
    }

    if (b->button(b, "upd.check", T(K("mtfmp.update.check", "Check now")), MTF_UI_BUTTON_NORMAL))
        infinity_update_check();
    if (v.checking) {
        b->busy(b, T(K("mtfmp.update.checking", "Checking releases...")));
        return;
    }

    switch (v.state) {
    case INFINITY_UPDATE_DEVELOPMENT:
        b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.update.dev", "Development build: update checks do not apply.")));
        break;
    case INFINITY_UPDATE_CURRENT:
        b->text(b, MTF_UI_TONE_OK, T(K("mtfmp.update.current", "Up to date.")));
        break;
    case INFINITY_UPDATE_AVAILABLE:
        SAY(MTF_UI_TONE_INFO, K("mtfmp.update.available", "MTFRecompMP {version} is available."), "version", v.latest);
        if (v.notes[0]) b->text(b, MTF_UI_TONE_DIM, v.notes);
        if (!v.can_install) {
            b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.update.manual", "Download the release zip from GitHub and extract it into mods/.")));
        } else if (b->button(b, "upd.install", T(K("mtfmp.update.install", "Install update")), MTF_UI_BUTTON_PRIMARY)) {
            asking = 1;
        }
        break;
    case INFINITY_UPDATE_FAILED:
        SAY(MTF_UI_TONE_WARN, K("mtfmp.update.failed", "Could not check releases: {why}"),
            "why", v.error[0] ? v.error : "network error");
        break;
    case INFINITY_UPDATE_STARTED:
        SAY(MTF_UI_TONE_INFO, K("mtfmp.update.started", "Updater started: {version} installs once the game exits."),
            "version", v.latest);
        break;
    case INFINITY_UPDATE_INSTALLED:
        SAY(MTF_UI_TONE_OK, K("mtfmp.update.installed", "{version} installed for the next launch."), "version", v.latest);
        break;
    default:
        b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.update.idle", "Not checked yet.")));
        break;
    }

    if (asking && v.state == INFINITY_UPDATE_AVAILABLE) {
        char msg[256];
        mtfmp_trf(b, msg, sizeof msg,
                  K("mtfmp.update.confirm_text", "The game will close, install MTFRecompMP {version}, and restart."),
                  "version", v.latest, NULL);
        const char *ans[1] = {T(K("mtfmp.update.install_now", "Install and close"))};
        int r = b->ask(b, "upd.ask", T(K("mtfmp.update.confirm", "Install update?")), msg, ans, 1, MTF_UI_BUTTON_PRIMARY);
        if (r) asking = 0;
        if (r == 1) infinity_update_install();
    }
}

enum { BUG_IDLE, BUG_RUNNING, BUG_DONE };
static atomic_int g_bug_state;
static InfinityReport g_bug;

static void bug_job(void *arg) {
    (void)arg;
    const char *mod = g_api && g_api->mod_dir ? g_api->mod_dir : ".";
    char server[256] = "", facts[512], path[8][700];
    seat_status(server, sizeof server, NULL, 0, NULL, 0);
    OwnAccount own;
    own_read(server, &own);
    static const struct { const char *file, *in_zip; uint32_t flags; } kFiles[8] = {   // from the mod's folder
        {"mtfmp.log", "mtfmp.log", 0},
        {"../../logs/mtf.log", "mtf-recompiled/mtf.log", 0},
        {"../../mtf.ini", "mtf-recompiled/mtf.ini", 0},
        {"../../logs/mtf.1.log", "mtf-recompiled/mtf.1.log", INFINITY_REPORT_IF_ROOM},
        {"../../logs/mtf.2.log", "mtf-recompiled/mtf.2.log", INFINITY_REPORT_IF_ROOM},
        {"../../mtfmp-crash.log", "crash/mtfmp-crash.log", 0},
        {"../../mtfmp-crash-*", "crash/", INFINITY_REPORT_IF_ROOM},
        {"../../logs/perf/run.prof", "perf/run.prof", INFINITY_REPORT_IF_ROOM},
    };
    InfinityReportFile files[8];
    for (int i = 0; i < 8; i++) {
        snprintf(path[i], sizeof path[i], "%s/%s", mod, kFiles[i].file);
        files[i] = (InfinityReportFile){path[i], kFiles[i].in_zip, kFiles[i].flags};
    }
    snprintf(facts, sizeof facts, "mtf-recompiled: %s\nServer: %s\nDebug mode: %s",
             g_api && g_api->port_version ? g_api->port_version : "?", server[0] ? server : "none", g_cfg.verbose ? "on" : "off");
    const char *secrets[2] = {own.pin, g_cfg.ticket};
    char logs[700];
    snprintf(logs, sizeof logs, "%s/../../logs", mod);
    InfinityReportConfig c = {
        .size = sizeof c, .file_count = 8, .id = "mtfmp", .name = "MTFRecompMP", .version = MTFMP_VERSION,
        .issues = "https://github.com/InfinityMP/MTFRecompMP/issues/new?template=bug_report.yml&labels=bug",
        .facts = facts, .secrets = secrets, .secret_count = 2, .files = files, .folder = logs,
    };
    memset(&g_bug, 0, sizeof g_bug);
    g_bug.size = sizeof g_bug;
    if (!infinity_report_make(&c, &g_bug)) mod_log("bug report: %s", g_bug.error);
    memset(&own, 0, sizeof own);
    atomic_store(&g_bug_state, BUG_DONE);
    ui_invalidate();
}
static void bug_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, button) + sizeof b->button) return;
    b->section(b, T(K("mtfmp.nav.bug", "Report a bug")));
    b->text(b, MTF_UI_TONE_NORMAL,
            T(K("mtfmp.bug.about", "Creates a redacted zip with runtime and mod logs on your Desktop for a GitHub issue.")));
    int st = atomic_load(&g_bug_state);
    if (st == BUG_RUNNING) {
        b->busy(b, T(K("mtfmp.bug.collecting", "Collecting logs...")));
        return;
    }
    if (b->button(b, "bug.make", T(K("mtfmp.bug.create", "Create bug report")), MTF_UI_BUTTON_PRIMARY)) {
        atomic_store(&g_bug_state, BUG_RUNNING);
        if (!net_post(bug_job, NULL)) atomic_store(&g_bug_state, st);
        return;
    }
    if (st != BUG_DONE) return;
    if (g_bug.zip[0]) {
        SAY(MTF_UI_TONE_OK, K("mtfmp.bug.saved", "Saved report archive: {path}"), "path", g_bug.zip);
        if (b->row_action(b, "bug.copy", T(K("mtfmp.bug.copy", "Copy archive path")), NULL, NULL))
            ui_clipboard_set(g_bug.zip);
    } else if (g_bug.error[0]) {
        b->text(b, MTF_UI_TONE_ERROR, g_bug.error);
    }
    if (g_bug.url[0] &&
        b->row_action(b, "bug.issue", T(K("mtfmp.bug.issue", "Open GitHub issue page")), "GitHub", NULL))
        ui_open_url(g_bug.url);
}

static void debug_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, row_toggle) + sizeof b->row_toggle) return;
    b->section(b, T(K("mtfmp.nav.debug", "Debug mode")));
    int on = g_cfg.verbose ? 1 : 0;
    if (b->row_toggle(b, "debug.verbose", T(K("mtfmp.debug.toggle", "Verbose network log")),
                      T(K("mtfmp.debug.desc", "Writes every HTTP request and traced SDK/socket call to mods/mtfmp/mtfmp.log.")), &on)) {
        g_cfg.verbose = on ? 1 : 0;
        const char *val = on ? "1" : "0";
        own_setting_set("debug", val);
        own_setting_set("verbose", val);
        mod_log("debug: verbose logging %s", on ? "on" : "off");
    }
}

// ---- About: the version, NobodyPlaysLonelyNow's attribution line (its ADDITIONAL-TERMS.md, sections 1 and 3: verbatim,
// untranslated, with the license and where the source is) and MTFRecompMP's own source ---------------------------------
#define NPLN_URL "https://github.com/InfinityMP/NobodyPlaysLonelyNow"
#define NPLN_ATTRIBUTION "Built on NobodyPlaysLonelyNow by anarqz, " NPLN_URL
#define LICENSE_LINE "GNU AGPL-3.0-or-later + ADDITIONAL-TERMS.md"
#define MTFMP_SOURCE_URL "https://github.com/InfinityMP/MTFRecompMP"

static void about_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, row_action) + sizeof b->row_action) return;
    b->section(b, T(K("mtfmp.nav.about", "About")));
    b->text(b, MTF_UI_TONE_NORMAL, "MTFRecompMP " MTFMP_VERSION);
    b->text(b, MTF_UI_TONE_NORMAL, NPLN_ATTRIBUTION);
    if (b->row_action(b, "about.npln", "NobodyPlaysLonelyNow", NPLN_URL, NULL)) ui_open_url(NPLN_URL);
    b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.about.license", "License (MTFRecompMP and NobodyPlaysLonelyNow):")));
    b->text(b, MTF_UI_TONE_NORMAL, LICENSE_LINE);
    if (b->row_action(b, "about.source", T(K("mtfmp.about.source", "MTFRecompMP source code")), MTFMP_SOURCE_URL, NULL))
        ui_open_url(MTFMP_SOURCE_URL);
}

// ---- Lifecycle -------------------------------------------------------------------------------------------------------
static void on_ui_close(void *user) {
    (void)user;
    atomic_store(&g_nav_ready, 0);
    atomic_store(&g_ui, NULL);
    i18n_closed();
    infinity_update_close();
}

static void on_update_changed(void *user) { (void)user, ui_invalidate(); }
static void on_update_quit(void *user) { (void)user, g_api->quit(); }

static void updates_start(void) {
    static char dir[700], data[700];
    char channel[16];
    snprintf(dir, sizeof dir, "%s", g_api && g_api->mod_dir ? g_api->mod_dir : ".");
    int elsewhere = plat_getenv("MTFMP_DATA_DIR", data, sizeof data) && data[0];
    int trials = own_setting("update_channel", NULL, channel, sizeof channel) && !strcmp(channel, "alpha");
    InfinityUpdateConfig c = {
        .size = sizeof c,
        .flags = INFINITY_UPDATE_ASK | (trials ? INFINITY_UPDATE_TRIALS : 0),
        .version = MTFMP_VERSION,
        .mod_folder = dir,
        .data_folder = elsewhere ? data : NULL,
        .changed = on_update_changed,
        .log = mtfmp_core_log,
        .quit = g_api && MTF_PLUGIN_HAS(g_api, quit) && g_api->quit ? on_update_quit : NULL,
    };
    if (!infinity_update_open(&c)) mod_log("update: it could not start");
}
static int table_ok(const MtfUiApi *ui) {
    return ui && ui->version >= MTF_UI_VERSION &&
           ui->size >= offsetof(MtfUiApi, on_close) + sizeof ui->on_close &&
           ui->page && ui->nav_item && ui->tab && ui->invalidate && ui->on_close;
}

int ui_start(void) {
    atomic_store(&g_ui, NULL);
    atomic_store(&g_nav_ready, 0);
    i18n_start();
    const MtfUiApi *ui = mtf_ui_get(g_api);
    if (!table_ok(ui)) {
        mod_log("ui: runtime does not expose ui extension v1; continuing headless");
        return 0;
    }

    atomic_store(&g_ui, ui);
    updates_start();

    MtfUiPage opt_pg = {
        .size = sizeof opt_pg,
        .layout = MTF_UI_LAYOUT_SIDEBAR_CONTENT,
        .id = PAGE_OPTIONS,
        .title = "MTFRecompMP",
        .start_entry = "account",
    };
    if (!ui->page(ui->ctx, &opt_pg)) {
        mod_log("ui: runtime refused options page registration");
        on_ui_close(NULL);
        return 0;
    }

    static const struct {
        const char *id;
        MtfmpText label;
        MtfUiBuildFn build;
    } kNav[] = {
        {"account", {K("mtfmp.nav.account", "Account")}, account_build},
        {"friends", {K("mtfmp.nav.friends", "Friends")}, friends_build},
        {"updates", {K("mtfmp.nav.updates", "Updates")}, updates_build},
        {"bug", {K("mtfmp.nav.bug", "Report a bug")}, bug_build},
        {"debug", {K("mtfmp.nav.debug", "Debug mode")}, debug_build},
        {"about", {K("mtfmp.nav.about", "About")}, about_build},
    };
    for (int i = 0; i < (int)(sizeof kNav / sizeof kNav[0]); i++) {
        MtfUiNavItem e = {
            .size = sizeof e,
            .page = PAGE_OPTIONS,
            .id = kNav[i].id,
            .label = kNav[i].label.en,
            .order = i,
            .build = kNav[i].build,
            .label_key = kNav[i].label.key,
        };
        ui->nav_item(ui->ctx, &e);
    }

    atomic_store(&g_nav_ready, 1);
    ui_friends_badge();
    ui->on_close(ui->ctx, on_ui_close, NULL);
    return 1;
}
