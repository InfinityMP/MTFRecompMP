// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// MTFRecompMP's UI pages inside mtf-recompiled's F1 menu (extension "ui", v1).
//
// Wires NPLN mod-core (online/core.h, providers.h, servers.h, account.h, friends.h, update.h, bugreport.h, inf.h)
// onto MtfUiApi / MtfUiBuilder so Account & Servers (InfUi), Friends, Updates, Bug Report, Debug Mode and About live inside
// the runtime's own overlay without adding any external launcher requirement.
#include "mod.h"
#include "ui_text.h"

#include "infinity/inf.h"
#include "online/account.h"
#include "online/bugreport.h"
#include "online/core.h"
#include "online/friends.h"
#include "online/providers.h"
#include "online/servers.h"
#include "online/store.h"
#include "online/update.h"
#include "plat.h"
#include "seatapi.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static void ui_open_url_cb(const char *url) {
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

int ui_online_ready(void) {
    OnlineSnapshot snap;
    online_core_snapshot(&snap);
    return snap.account_read && snap.server[0] && snap.name[0] && snap.has_pin && snap.consent;
}

// ---- OnlineHost callbacks (called on the online core's worker thread) ------------------------------------------------
static void host_log(void *ctx, const char *line) { mtfmp_core_log(ctx, line); }

static int host_setting_get(void *ctx, const char *key, char *out, size_t cap) {
    (void)ctx;
    if (!key || !out || !cap) return 0;
    out[0] = 0;
    const MtfUiApi *ui = ui_api();
    if (ui && ui->setting_get && ui->setting_get(ui->ctx, key, out, cap)) return out[0] != 0;
    if (g_api && MTF_PLUGIN_HAS(g_api, setting_get) && g_api->setting_get && g_api->setting_get(key, out, cap))
        return out[0] != 0;
    return 0;
}

static int host_setting_set(void *ctx, const char *key, const char *value) {
    (void)ctx;
    if (!key) return 0;
    const MtfUiApi *ui = ui_api();
    if (ui && ui->setting_set && ui->setting_set(ui->ctx, key, value)) return 1;
    if (g_api && MTF_PLUGIN_HAS(g_api, setting_set) && g_api->setting_set &&
        g_api->setting_set(key, value))
        return 1;
    mod_log("ui: setting_set(%s) failed", key);
    return 0;
}

static void host_invalidate(void *ctx) {
    (void)ctx;
    ui_invalidate();
}

static void apply_seat_job(void *arg) {
    (void)arg;
    seat_apply();
}

static void on_core_changed(void) {
    if (online_core_running()) online_core_post(apply_seat_job, NULL);
    ui_invalidate();
}

static void on_friends_changed(void) {
    const MtfUiApi *ui = ui_api();
    int online = 0, reqs = 0;
    friends_counts(&online, &reqs);
    if (ui && atomic_load(&g_nav_ready) && reqs != atomic_exchange(&g_friend_reqs, reqs)) {
        static const MtfmpText f_lbl = {K("mtfmp.nav.friends", "Friends")};
        MtfUiNavItem e = {
            .size = sizeof e, .page = PAGE_OPTIONS, .id = "friends",
            .label = f_lbl.en, .badge = reqs, .order = 1, .label_key = f_lbl.key,
        };
        if (ui->nav_item) ui->nav_item(ui->ctx, &e);
    }
    ui_invalidate();
}

static void on_update_changed(void) { ui_invalidate(); }

// ---- InfUi adapter over MtfUiBuilder ---------------------------------------------------------------------------------
#define B ((const MtfUiBuilder *)ctx)

static void u_heading(void *ctx, const char *text) {
    if (MTF_UI_HAS(B, MtfUiBuilder, heading) && B->heading) B->heading(B, text);
    else B->section(B, text);
}
static void u_section(void *ctx, const char *title) { B->section(B, title); }
static void u_text(void *ctx, int tone, const char *text) { B->text(B, (uint32_t)tone, text); }
static void u_busy(void *ctx, const char *text) { B->busy(B, text); }
static void u_spacer(void *ctx, float height) { B->spacer(B, height); }
static void u_disabled(void *ctx, int on) { B->disabled(B, on); }
static int u_card(void *ctx, const char *id, const char *title, const char *text, int tone) {
    return B->card(B, id, title, text, NULL, (uint32_t)tone);
}
static int u_field(void *ctx, const char *id, const char *label, const char *hint, char *buf, int cap, int kind) {
    MtfUiTextRule rule = {.size = sizeof rule};
    if (kind == INF_FIELD_NAME) {
        rule.flags = MTF_INPUT_NAME;
        rule.min_chars = 3;
        rule.max_chars = 16;
    } else if (kind == INF_FIELD_PIN) {
        rule.flags = MTF_INPUT_DIGITS | MTF_INPUT_PASSWORD;
        rule.min_chars = 6;
        rule.max_chars = 6;
    }
    if (MTF_UI_HAS(B, MtfUiBuilder, row_text2) && B->row_text2)
        return B->row_text2(B, id, label, hint, buf, cap, &rule);
    return B->row_text(B, id, label, hint, buf, cap, rule.flags);
}
static int u_button(void *ctx, const char *id, const char *label, int style) {
    uint32_t st = MTF_UI_BUTTON_NORMAL;
    if (style == INF_BUTTON_DISCORD || style == INF_BUTTON_PRIMARY) st = MTF_UI_BUTTON_PRIMARY;
    else if (style == INF_BUTTON_DANGER) st = MTF_UI_BUTTON_DANGER;
    return B->button(B, id, label, st);
}
static int u_row(void *ctx, const char *id, const char *label, const char *value) {
    return B->row_action(B, id, label, value, NULL);
}
static int u_ask(void *ctx, const char *id, const char *title, const char *text, const char *yes, int style) {
    const char *answers[1] = {yes};
    int r = B->ask(B, id, title, text, answers, 1, (uint32_t)style);
    return r > 0 ? 1 : r;
}
static void u_list_begin(void *ctx, const char *id, const char *empty_text) { B->list_begin(B, id, empty_text); }
static int u_list_item(void *ctx, const char *id, const char *title, const char *subtitle, const char *detail,
                       int tone, const char *action) {
    const char *choose_lbl = mtfmp_tr(B, K("mtfmp.account.choose", "Choose"));
    const char *actions[2] = {choose_lbl, action};
    if (MTF_UI_HAS(B, MtfUiBuilder, list_item2) && B->list_item2) {
        MtfUiListItem it = {
            .size = sizeof it,
            .id = id,
            .title = title,
            .detail = detail,
            .subtitle = subtitle,
            .tone = (uint32_t)tone,
            .actions = action ? actions : NULL,
            .n_actions = action ? 2 : 0,
        };
        int got = B->list_item2(B, &it);
        return action && got >= 2 ? got - 1 : got;
    }
    int got = B->list_item(B, id, title, detail, NULL, 0, action ? actions : NULL, action ? 2 : 0);
    return action && got >= 2 ? got - 1 : got;
}
static void u_list_end(void *ctx) { B->list_end(B); }

static void u_steps(void *ctx, int step, int total, const char *text) {
    if (!MTF_UI_HAS(B, MtfUiBuilder, progress) || !B->progress) {
        B->text(B, MTF_UI_TONE_DIM, text);
        return;
    }
    char of[32];
    char sbuf[16], tbuf[16];
    mtfmp_trf(B, of, sizeof of, K("mtfmp.account.step_of", "{step} of {total}"),
              "step", mtfmp_num(sbuf, sizeof sbuf, step),
              "total", mtfmp_num(tbuf, sizeof tbuf, total), NULL);
    B->progress(B, text, total > 0 ? (float)step / (float)total : 0.0f, of, MTF_UI_TONE_NORMAL);
}

static int u_toggle(void *ctx, const char *id, const char *label, const char *caption, int *on) {
    if (id && !strcmp(id, "inf.consent") && on) {
        if (*on == 0) {
            B->text(B, MTF_UI_TONE_NORMAL,
                    mtfmp_tr(B, K("mtfmp.privacy.consent_prompt",
                                  "Privacy policy (18+): confirm that you are 18 or older and accept to play online.")));
            if (caption && *caption) B->text(B, MTF_UI_TONE_DIM, caption);
            if (B->button(B, id, mtfmp_tr(B, K("mtfmp.privacy.accept_btn", "Accept (18+)")), MTF_UI_BUTTON_PRIMARY)) {
                *on = 1;
                return 1;
            }
            return 0;
        }
        B->text(B, MTF_UI_TONE_OK,
                mtfmp_tr(B, K("mtfmp.privacy.consent_accepted", "Privacy policy (18+): accepted.")));
        if (caption && *caption) B->text(B, MTF_UI_TONE_DIM, caption);
        if (B->button(B, id, mtfmp_tr(B, K("mtfmp.privacy.withdraw_btn", "Withdraw consent")), MTF_UI_BUTTON_DANGER)) {
            *on = 0;
            return 1;
        }
        return 0;
    }
    return B->row_toggle(B, id, label, caption, on);
}

static uint32_t g_doc_rev;
static int g_doc_set;
static int has_documents(const MtfUiBuilder *b) {
    const MtfUiApi *ui = ui_api();
    return ui && MTF_UI_HAS(ui, MtfUiApi, document_set) && ui->document_set &&
           MTF_UI_HAS(b, MtfUiBuilder, document) && b->document;
}
static void u_document(void *ctx, const char *id, const char *text, unsigned len, uint32_t rev) {
    const MtfUiApi *ui = ui_api();
    if (!g_doc_set || rev != g_doc_rev) {
        g_doc_set = ui->document_set(ui->ctx, id, text, len);
        g_doc_rev = rev;
    }
    if (g_doc_set) B->document(B, id);
}

static int u_copy(void *ctx, const char *text) {
    (void)ctx;
    return ui_clipboard_set(text);
}

static void u_status(const InfUi *ui) {
    char base[256] = "", tag[64] = "";
    int st = seat_status(base, sizeof base, tag, sizeof tag);
    const MtfUiBuilder *b = (const MtfUiBuilder *)ui->ctx;
    int tone = MTF_UI_TONE_DIM;
    const char *line = T(K("mtfmp.seat.none", "Idle until online play starts"));
    if (st == SEAT_SEATED) {
        tone = MTF_UI_TONE_OK;
        line = T(K("mtfmp.seat.seated", "Seated and ready for online play"));
    } else if (st == SEAT_WAITING) {
        tone = MTF_UI_TONE_INFO;
        line = T(K("mtfmp.seat.waiting", "Waiting for seat..."));
    } else if (st == SEAT_REFUSED) {
        tone = MTF_UI_TONE_ERROR;
        line = T(K("mtfmp.seat.refused_short", "Server refused credentials or consent"));
    }
    ui->list_begin(ui->ctx, "mod.status", "");
    ui->list_item(ui->ctx, "mod.seat", T(K("mtfmp.account.seat", "Seat")), line, NULL, tone, NULL);
    ui->list_end(ui->ctx);
}

static void u_privacy_notes(const InfUi *ui) {
    const MtfUiBuilder *b = (const MtfUiBuilder *)ui->ctx;
    ui->text(ui->ctx, INF_TONE_NORMAL,
             T(K("mtfmp.privacy.p1", "MTFRecompMP keeps your gamertag, a hash of your PIN, your friends list, and any report you file on the chosen server.")));
    ui->text(ui->ctx, INF_TONE_DIM,
             T(K("mtfmp.privacy.p2", "Nothing here contacts Nintendo or Studio servers. Community servers are operated independently.")));
}

#undef B

// ---- Pages -----------------------------------------------------------------------------------------------------------
static void account_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, list_end) + sizeof b->list_end) return;
    atomic_store(&g_ui_shown_at, plat_ms());
    InfUi ui = {
        .ctx = (void *)b,
        .opened = b->opened,
        .heading = u_heading,
        .section = u_section,
        .text = u_text,
        .busy = u_busy,
        .spacer = u_spacer,
        .disabled = u_disabled,
        .card = u_card,
        .field = u_field,
        .button = u_button,
        .row = u_row,
        .ask = u_ask,
        .list_begin = u_list_begin,
        .list_item = u_list_item,
        .list_end = u_list_end,
        .steps = u_steps,
        .toggle = u_toggle,
        .document = has_documents(b) ? u_document : NULL,
        .sidebar = NULL,
        .centered = NULL,
        .copy = u_copy,
        .play = NULL,
        .status = u_status,
        .privacy_notes = u_privacy_notes,
    };
    inf_page(&ui);
}

static void friends_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, list_end) + sizeof b->list_end) return;
    static FriendsView v;
    static char add_name[SEATAPI_NAME_MAX + 1];
    static char rm_name[SEATAPI_NAME_MAX + 1];
    if (b->opened) {
        friends_note_clear();
        friends_wake();
        rm_name[0] = 0;
    }
    friends_view(&v);
    b->section(b, T(K("mtfmp.nav.friends", "Friends")));
    if (v.state == FRIENDS_NO_ACCOUNT) {
        b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.friends.need_account", "Choose a server and gamertag under Account first.")));
        return;
    }
    if (v.state == FRIENDS_NO_CONSENT) {
        b->text(b, MTF_UI_TONE_WARN, T(K("mtfmp.friends.need_consent", "Accept the server's privacy policy under Account first.")));
        return;
    }
    if (v.note != FRIENDS_NOTE_NONE) {
        uint32_t tone = friends_note_failed(v.note) ? MTF_UI_TONE_WARN : MTF_UI_TONE_OK;
        const char *detail = v.note_detail[0] ? v.note_detail : v.note_name;
        if (detail[0]) SAY(tone, K("mtfmp.friends.note_detail", "{name}: updated ({state})"),
                           "name", v.note_name[0] ? v.note_name : "-", "state", detail);
    }

    MtfUiTextRule tr = {.size = sizeof tr, .flags = MTF_INPUT_NAME, .min_chars = 3, .max_chars = SEATAPI_NAME_MAX};
    if (MTF_UI_HAS(b, MtfUiBuilder, row_text2) && b->row_text2)
        b->row_text2(b, "fr.add_name", T(K("mtfmp.friends.add", "Add a friend")),
                     T(K("mtfmp.friends.add_hint", "Enter gamertag")), add_name, (int)sizeof add_name, &tr);
    else
        b->row_text(b, "fr.add_name", T(K("mtfmp.friends.add", "Add a friend")),
                    T(K("mtfmp.friends.add_hint", "Enter gamertag")), add_name, (int)sizeof add_name, MTF_INPUT_NAME);

    if (b->button(b, "fr.add_btn", T(K("mtfmp.friends.send", "Send request")), MTF_UI_BUTTON_PRIMARY)) {
        if (friends_act(FRIENDS_ADD, add_name)) add_name[0] = 0;
    }

    if (v.list.nincoming > 0) {
        b->section(b, T(K("mtfmp.friends.incoming", "Incoming requests")));
        b->list_begin(b, "fr.in", "");
        const char *acts[2] = {T(K("mtfmp.friends.accept", "Accept")), T(K("mtfmp.friends.decline", "Decline"))};
        for (int i = 0; i < v.list.nincoming; i++) {
            char id[40];
            snprintf(id, sizeof id, "in.%s", v.list.incoming[i].name);
            int got = b->list_item(b, id, v.list.incoming[i].name, NULL, NULL, 0, acts, 2);
            if (got == 1) friends_act(FRIENDS_ACCEPT, v.list.incoming[i].name);
            else if (got == 2) friends_act(FRIENDS_DECLINE, v.list.incoming[i].name);
        }
        b->list_end(b);
    }

    b->section(b, T(K("mtfmp.friends.list", "Your friends")));
    b->list_begin(b, "fr.list", T(K("mtfmp.friends.empty", "No friends yet.")));
    const char *rm_acts[1] = {T(K("mtfmp.friends.remove", "Remove"))};
    for (int i = 0; i < v.list.nfriends; i++) {
        const SeatApiFriend *f = &v.list.friends[i];
        char id[40];
        snprintf(id, sizeof id, "fr.%s", f->name);
        const char *st = f->game_name[0] ? f->game_name : f->state;
        uint32_t tone = !strcmp(f->state, "playing") ? MTF_UI_TONE_OK
                      : !strcmp(f->state, "online") ? MTF_UI_TONE_INFO : MTF_UI_TONE_DIM;
        if (MTF_UI_HAS(b, MtfUiBuilder, list_item2) && b->list_item2) {
            MtfUiListItem it = {
                .size = sizeof it, .id = id, .title = f->name, .detail = st,
                .tone = tone, .actions = rm_acts, .n_actions = 1,
            };
            if (b->list_item2(b, &it) == 1) snprintf(rm_name, sizeof rm_name, "%s", f->name);
        } else {
            if (b->list_item(b, id, f->name, st, NULL, 0, rm_acts, 1) == 1)
                snprintf(rm_name, sizeof rm_name, "%s", f->name);
        }
    }
    b->list_end(b);

    if (rm_name[0]) {
        char q[128];
        mtfmp_trf(b, q, sizeof q, K("mtfmp.friends.remove_q", "Remove {name} from your friends?"), "name", rm_name, NULL);
        const char *ans[1] = {T(K("mtfmp.friends.remove", "Remove"))};
        int r = b->ask(b, "fr.rm_ask", q, NULL, ans, 1, MTF_UI_BUTTON_DANGER);
        if (r == 1) friends_act(FRIENDS_REMOVE, rm_name);
        if (r != 0) rm_name[0] = 0;
    }

    if (v.list.noutgoing > 0) {
        b->section(b, T(K("mtfmp.friends.outgoing", "Sent requests")));
        b->list_begin(b, "fr.out", "");
        const char *acts[1] = {T(K("mtfmp.friends.cancel", "Cancel"))};
        for (int i = 0; i < v.list.noutgoing; i++) {
            char id[40];
            snprintf(id, sizeof id, "out.%s", v.list.outgoing[i].name);
            if (b->list_item(b, id, v.list.outgoing[i].name, NULL, NULL, 0, acts, 1) == 1)
                friends_act(FRIENDS_CANCEL, v.list.outgoing[i].name);
        }
        b->list_end(b);
    }
}

static void updates_build(const MtfUiBuilder *b, void *user) {
    (void)user;
    if (!b || b->size < offsetof(MtfUiBuilder, button) + sizeof b->button) return;
    static UpdateView v;
    static int asking;
    if (b->opened) asking = 0;
    update_view(&v);

    b->section(b, T(K("mtfmp.nav.updates", "Updates")));
    SAY(MTF_UI_TONE_NORMAL, K("mtfmp.update.version", "MTFRecompMP {version}"),
        "version", v.current[0] ? v.current : MTFMP_VERSION);

    const char *channels[2] = {
        T(K("mtfmp.update.stable", "Stable")),
        T(K("mtfmp.update.alpha", "Alpha (release candidates too)")),
    };
    int channel = v.alpha != 0;
    if (b->row_choice(b, "upd.channel", T(K("mtfmp.update.channel", "Channel")),
                      T(K("mtfmp.update.channel_desc", "Alpha also checks pre-release versions.")),
                      channels, 2, &channel))
        update_set_alpha(channel == 1);

    if (b->button(b, "upd.check", T(K("mtfmp.update.check", "Check now")), MTF_UI_BUTTON_NORMAL))
        update_check();
    if (v.checking) {
        b->busy(b, T(K("mtfmp.update.checking", "Checking releases...")));
        return;
    }

    switch (v.state) {
    case UPDATE_DEV:
        b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.update.dev", "Development build: update checks do not apply.")));
        break;
    case UPDATE_CURRENT:
        b->text(b, MTF_UI_TONE_OK, T(K("mtfmp.update.current", "Up to date.")));
        break;
    case UPDATE_AVAILABLE:
        SAY(MTF_UI_TONE_INFO, K("mtfmp.update.available", "MTFRecompMP {version} is available."), "version", v.latest);
        if (v.notes[0]) b->text(b, MTF_UI_TONE_DIM, v.notes);
        if (!v.can_install) {
            b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.update.manual", "Download the release zip from GitHub and extract it into mods/.")));
        } else if (b->button(b, "upd.install", T(K("mtfmp.update.install", "Install update")), MTF_UI_BUTTON_PRIMARY)) {
            asking = 1;
        }
        break;
    case UPDATE_FAILED:
        SAY(MTF_UI_TONE_WARN, K("mtfmp.update.failed", "Could not check releases: {why}"),
            "why", v.error[0] ? v.error : "network error");
        break;
    case UPDATE_STARTED:
        SAY(MTF_UI_TONE_INFO, K("mtfmp.update.started", "Updater started: {version} installs once the game exits."),
            "version", v.latest);
        break;
    case UPDATE_INSTALLED:
        SAY(MTF_UI_TONE_OK, K("mtfmp.update.installed", "{version} installed for the next launch."), "version", v.latest);
        break;
    default:
        b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.update.idle", "Not checked yet.")));
        break;
    }

    if (asking && v.state == UPDATE_AVAILABLE) {
        char msg[256];
        mtfmp_trf(b, msg, sizeof msg,
                  K("mtfmp.update.confirm_text", "The game will close, install MTFRecompMP {version}, and restart."),
                  "version", v.latest, NULL);
        const char *ans[1] = {T(K("mtfmp.update.install_now", "Install and close"))};
        int r = b->ask(b, "upd.ask", T(K("mtfmp.update.confirm", "Install update?")), msg, ans, 1, MTF_UI_BUTTON_PRIMARY);
        if (r) asking = 0;
        if (r == 1) update_install();
    }
}

enum { BUG_IDLE, BUG_RUNNING, BUG_DONE };
static atomic_int g_bug_state;
static BugReportOut g_bug_out;

static void bug_job(void *arg) {
    (void)arg;
    char net[256] = "";
    if (online_core_setting_get("seat", net, sizeof net)) {
        char buf[300];
        snprintf(buf, sizeof buf, "server %s", net);
        snprintf(net, sizeof net, "%s", buf);
    }
    BugReportIn in = {
        .mod_dir = g_api ? g_api->mod_dir : ".",
        .mod_version = MTFMP_VERSION,
        .recomp_version = (g_api && g_api->port_version) ? g_api->port_version : "unknown",
        .network = net,
        .debug_mode = g_cfg.verbose,
        .in_game = 1,
    };
    bugreport_make(&in, NULL, &g_bug_out);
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
        if (!online_core_post(bug_job, NULL)) atomic_store(&g_bug_state, st);
        return;
    }
    if (st != BUG_DONE) return;
    if (g_bug_out.ok) {
        SAY(MTF_UI_TONE_OK, K("mtfmp.bug.saved", "Saved report archive: {path}"), "path", g_bug_out.zip);
        if (b->row_action(b, "bug.copy", T(K("mtfmp.bug.copy", "Copy archive path")), NULL, NULL))
            ui_clipboard_set(g_bug_out.zip);
    } else if (g_bug_out.why[0]) {
        b->text(b, MTF_UI_TONE_ERROR, g_bug_out.why);
    }
    if (g_bug_out.url[0] &&
        b->row_action(b, "bug.issue", T(K("mtfmp.bug.issue", "Open GitHub issue page")), "GitHub", NULL))
        ui_open_url_cb(g_bug_out.url);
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
        host_setting_set(NULL, "debug", val);
        host_setting_set(NULL, "verbose", val);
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
    if (b->row_action(b, "about.npln", "NobodyPlaysLonelyNow", NPLN_URL, NULL)) ui_open_url_cb(NPLN_URL);
    b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.about.license", "License (MTFRecompMP and NobodyPlaysLonelyNow):")));
    b->text(b, MTF_UI_TONE_NORMAL, LICENSE_LINE);
    if (b->row_action(b, "about.source", T(K("mtfmp.about.source", "MTFRecompMP source code")), MTFMP_SOURCE_URL, NULL))
        ui_open_url_cb(MTFMP_SOURCE_URL);
}

// ---- Lifecycle -------------------------------------------------------------------------------------------------------
static void on_ui_close(void *user) {
    (void)user;
    atomic_store(&g_nav_ready, 0);
    atomic_store(&g_ui, NULL);
    i18n_closed();
    char base[300] = "", token[160] = "";
    if (friends_presence(base, sizeof base, token, sizeof token)) {
        seatapi_set_timeout_ms(800);
        seatapi_presence_end(base, token);
        seatapi_set_timeout_ms(0);
    }
    memset(token, 0, sizeof token);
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

    static char dir_buf[512];
    const char *dir = "https://beholder.infinitymp.dev";
    if (plat_getenv("MTFMP_DIRECTORY", dir_buf, sizeof dir_buf) && dir_buf[0]) dir = dir_buf;
    static OnlineProvider kProviders[1];
    kProviders[0] = (OnlineProvider){
        .id = "infinity",
        .name = "Infinity",
        .about = "Community servers listed by Beholder.",
        .directory = dir,
    };
    providers_set(kProviders, 1);

    online_core_set_server_key("seat");
    if (MTF_UI_HAS(ui, MtfUiApi, data_dir) && ui->data_dir) {
        char data[512] = "";
        if (ui->data_dir(ui->ctx, data, sizeof data) && data[0]) {
            servers_set_dir(data);
            if (g_cfg.slot > 1) {
                char sdir[600];
                snprintf(sdir, sizeof sdir, "%s/store", data);
                plat_mkdirs(sdir);
                store_set_dir(sdir);
                mod_log("account: slot %d using isolated store %s", g_cfg.slot, sdir);
            }
        }
    }
    servers_on_selected = account_server_selected;

    static const char *const kLogs[] = {"mtf.log", NULL};
    static const char *const kOldLogs[] = {"mtf.1.log", "mtf.2.log", NULL};
    static const char *const kGameFiles[] = {"mtf.ini", NULL};
    static const BugReportRuntime kRtFiles = {
        .log_dir = "logs",
        .logs = kLogs,
        .old_logs = kOldLogs,
        .game_files = kGameFiles,
        .settings = "mtf.ini",
        .perf_log = 0,
    };
    bugreport_set_runtime(&kRtFiles);

    atomic_store(&g_ui, ui);

    OnlineHost host = {
        .ctx = NULL,
        .where = ONLINE_HOST_GAME,
        .log = host_log,
        .setting_get = host_setting_get,
        .setting_set = host_setting_set,
        .invalidate = host_invalidate,
    };
    online_core_start(&host);
    providers_load();
    servers_follow();
    inf_start();
    inf_set_links(NULL, NULL, ui_open_url_cb);
    online_core_on_change(on_core_changed);
    friends_on_changed(on_friends_changed);
    friends_start();
    update_on_change(on_update_changed);
    update_start(MTFMP_VERSION, (g_api && g_api->mod_dir) ? g_api->mod_dir : ".", ONLINE_HOST_GAME);
    if (g_api && MTF_PLUGIN_HAS(g_api, quit) && g_api->quit) update_set_quit(g_api->quit);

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
    ui->on_close(ui->ctx, on_ui_close, NULL);
    return 1;
}
