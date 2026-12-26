// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// The Account page (who plays, and on which server) and the Friends page.
#include "net.h"
#include "ui_text.h"
#include "infinity_load.h"
#include "infinity_page.h"
#include "plat.h"
#include "seatapi.h"

#include <stdio.h>
#include <string.h>

// ---- the ready-made account page (infinity-sdk/parts), drawn with the runtime's own elements
#define B ((const MtfUiBuilder *)user)

static uint32_t tone_of(uint32_t t) {
    static const uint32_t tones[] = {MTF_UI_TONE_NORMAL, MTF_UI_TONE_DIM, MTF_UI_TONE_OK, MTF_UI_TONE_WARN, MTF_UI_TONE_ERROR};
    return t < sizeof tones / sizeof tones[0] ? tones[t] : MTF_UI_TONE_NORMAL;
}
static void heading(const MtfUiBuilder *b, const char *text) {
    if (MTF_UI_HAS(b, MtfUiBuilder, heading) && b->heading) b->heading(b, text);
    else b->section(b, text);
}
static void name_field(const MtfUiBuilder *b, const char *id, const char *label, const char *hint, char *text, int cap) {
    MtfUiTextRule rule = {.size = sizeof rule, .flags = MTF_INPUT_NAME, .min_chars = 3, .max_chars = SEATAPI_NAME_MAX};
    if (MTF_UI_HAS(b, MtfUiBuilder, row_text2) && b->row_text2) b->row_text2(b, id, label, hint, text, cap, &rule);
    else b->row_text(b, id, label, hint, text, cap, rule.flags);
}

static void p_heading(void *user, const char *text) { heading(B, text); }
static void p_text(void *user, uint32_t tone, const char *text) { B->text(B, tone_of(tone), text); }
static void p_busy(void *user, const char *text) { B->busy(B, text); }
static int p_button(void *user, const char *id, const char *label, uint32_t style, uint32_t enabled) {
    if (!enabled) B->disabled(B, 1);
    int hit = B->button(B, id, label, style == INFINITY_BUTTON_MAIN ? MTF_UI_BUTTON_PRIMARY : style == INFINITY_BUTTON_DANGER ? MTF_UI_BUTTON_DANGER : MTF_UI_BUTTON_NORMAL);
    if (!enabled) B->disabled(B, 0);
    return hit && enabled;
}
static void p_field(void *user, const char *id, const char *label, const char *hint, char *text, uint32_t cap) {
    name_field(B, id, label, hint, text, (int)cap);
}
static int p_ask(void *user, const char *id, const char *question, const char *yes, uint32_t style) {
    const char *answers[1] = {yes};
    int r = B->ask(B, id, question, NULL, answers, 1, style == INFINITY_BUTTON_DANGER ? MTF_UI_BUTTON_DANGER : MTF_UI_BUTTON_PRIMARY);
    return r > 0 ? 1 : r;
}
static int p_open_url(void *user, const char *url) {
    (void)user;
    ui_open_url(url);
    return 1;
}
static const char *p_translate(void *user, const char *key, const char *english) {
    const char *text = mtfmp_tr(B, key, english);
    return text && mod_same_conversions(text, english) ? text : english;
}
#undef B

// The table of infinity_load.h is each source file's own.
static Infinity *hold(void) {
    static int loaded;
    Infinity *inf = net_hold();
    if (inf && !loaded && !(loaded = infinity_load(net_library(), plat_dl_sym))) {
        net_release();
        return NULL;
    }
    return inf;
}

// ---- Account
static void say_note(const MtfUiBuilder *b) {
    char note[256];
    if (net_note(note, sizeof note)) b->text(b, MTF_UI_TONE_WARN, note);
}

static void say_missing(const MtfUiBuilder *b) {
    b->text(b, MTF_UI_TONE_WARN, T(K("mtfmp.infinity.missing", "A part of the mod is missing (the Infinity library). Install the mod again to sign in with Infinity.")));
}

static void infinity_part(const MtfUiBuilder *b) {
    Infinity *inf = hold();
    if (!inf) {
        say_missing(b);
        return;
    }
    InfinityPageUi ui = {
        .size = sizeof ui, .opened = (uint32_t)b->opened, .user = (void *)b,
        .heading = p_heading, .text = p_text, .busy = p_busy, .button = p_button, .field = p_field, .ask = p_ask,
        .open_url = p_open_url, .translate = p_translate,
    };
    infinity_page(inf, &ui);
    net_release();
}

static void policy_part(const MtfUiBuilder *b, const OwnView *v) {
    static uint32_t shown;
    const MtfUiApi *ui = ui_api();
    if (!v->policy) {
        b->busy(b, T(K("mtfmp.own.policy_loading", "Reading the privacy policy...")));
        return;
    }
    if (!v->policy[0]) return;
    int documents = ui && MTF_UI_HAS(ui, MtfUiApi, document_set) && ui->document_set && MTF_UI_HAS(b, MtfUiBuilder, document) && b->document;
    if (!documents) {
        b->text(b, MTF_UI_TONE_DIM, v->policy);
        return;
    }
    if (shown != v->policy_rev && ui->document_set(ui->ctx, "policy", v->policy, strlen(v->policy))) shown = v->policy_rev;
    if (shown == v->policy_rev) b->document(b, "policy");
}

// A server with name-and-PIN accounts of its own
static void own_part(const MtfUiBuilder *b, const char *server) {
    static char name[SEATAPI_NAME_MAX + 1], pin[SEATAPI_PIN_LEN + 1];
    static int leaving;
    OwnAccount a;
    OwnView v;
    own_read(server, &a);
    own_view(server, &v);
    if (b->opened) name[0] = 0, pin[0] = 0, leaving = 0;
    heading(b, T(K("mtfmp.own.title", "Your gamertag on this server")));
    if (!a.name[0] || !a.pin[0]) {
        b->text(b, MTF_UI_TONE_NORMAL, T(K("mtfmp.own.about", "This server has accounts of its own. Don't use your Infinity PIN here.")));
        name_field(b, "own.name", T(K("mtfmp.own.gamertag", "Gamertag")), NULL, name, (int)sizeof name);
        b->row_text(b, "own.pin", T(K("mtfmp.own.pin", "PIN")), NULL, pin, (int)sizeof pin, MTF_INPUT_DIGITS | MTF_INPUT_PASSWORD);
        if (v.busy) {
            b->busy(b, T(K("mtfmp.own.asking", "Asking the server...")));
            return;
        }
        int in = b->button(b, "own.in", T(K("mtfmp.own.sign_in", "Sign in")), MTF_UI_BUTTON_PRIMARY);
        int make = b->button(b, "own.new", T(K("mtfmp.own.create", "Make a new gamertag")), MTF_UI_BUTTON_NORMAL);
        if (in || make) {
            own_sign_in(server, name, pin, make);
            memset(pin, 0, sizeof pin);
        }
        return;
    }
    b->text(b, MTF_UI_TONE_OK, a.name);
    if (v.new_pin[0]) {
        b->section(b, T(K("mtfmp.own.your_pin", "Your PIN")));
        b->text(b, MTF_UI_TONE_NORMAL, v.new_pin);
        b->text(b, MTF_UI_TONE_WARN, T(K("mtfmp.own.keep_pin", "Keep it: it signs you in on another PC.")));
    }
    if (!a.consent) {
        b->text(b, MTF_UI_TONE_NORMAL, T(K("mtfmp.privacy.consent_prompt", "Accept the privacy policy to play online.")));
        policy_part(b, &v);
        if (v.busy) b->busy(b, T(K("mtfmp.own.asking", "Asking the server...")));
        else if (v.policy && b->button(b, "own.accept", T(K("mtfmp.privacy.accept_btn", "I'm 18 or older and I accept the privacy policy")), MTF_UI_BUTTON_PRIMARY)) own_accept(server);
    }
    if (b->button(b, "own.out", T(K("mtfmp.own.sign_out", "Sign out")), MTF_UI_BUTTON_NORMAL)) leaving = 1;
    if (leaving) {
        const char *yes[1] = {T(K("mtfmp.own.sign_out", "Sign out"))};
        int r = b->ask(b, "own.out_ask", T(K("mtfmp.own.sign_out_q", "Sign out on this PC?")),
                       T(K("mtfmp.own.sign_out_text", "Your gamertag stays on the server. Sign in again with its PIN.")), yes, 1, MTF_UI_BUTTON_DANGER);
        if (r) leaving = 0;
        if (r == 1) {
            own_forget(server);
            net_apply();
        }
    }
    memset(&a, 0, sizeof a);
}

static void seat_part(const MtfUiBuilder *b, const char *server, const char *why, int state) {
    uint32_t tone = MTF_UI_TONE_DIM;
    const char *line = T(K("mtfmp.seat.none", "Idle until online play starts"));
    if (state == SEAT_SEATED) tone = MTF_UI_TONE_OK, line = T(K("mtfmp.seat.seated", "Seated and ready for online play"));
    else if (state == SEAT_WAITING) tone = MTF_UI_TONE_INFO, line = T(K("mtfmp.seat.waiting", "Waiting for seat..."));
    else if (state == SEAT_REFUSED) tone = MTF_UI_TONE_ERROR, line = why[0] ? why : T(K("mtfmp.seat.refused_short", "The server doesn't let you in."));
    else if (state == SEAT_NO_PLAYER) tone = MTF_UI_TONE_WARN, line = T(K("mtfmp.seat.sign_in", "Sign in to play online."));
    if (server[0]) b->text(b, MTF_UI_TONE_NORMAL, server);
    b->text(b, tone, line);
}

static void server_part(const MtfUiBuilder *b, const char *server, const char *why, int state) {
    static NetServer list[NET_SERVERS];
    static char typed[256];
    int failed, n = net_servers(list, NET_SERVERS, &failed), any = 0;
    b->section(b, T(K("mtfmp.server.title", "Server")));
    seat_part(b, server, why, state);
    say_note(b);
    const char *choose[1] = {T(K("mtfmp.account.choose", "Choose"))};
    if (!n) b->text(b, MTF_UI_TONE_DIM, failed || net_missing() ? T(K("mtfmp.server.list_failed", "The server list can't be read right now."))
                                               : T(K("mtfmp.server.looking", "Looking for servers...")));
    for (int i = 0; i < n; i++) {   // the official ones come first
        if (!i || list[i].official != list[i - 1].official) {
            if (any++) b->list_end(b);
            b->section(b, list[i].official ? T(K("mtfmp.server.official", "Official servers")) : T(K("mtfmp.server.community", "Community servers")));
            b->list_begin(b, list[i].official ? "srv.official" : "srv.community", "");
        }
        char id[24], detail[96], ms[24] = "";
        unsigned h = 2166136261u;
        for (const char *p = list[i].address; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
        snprintf(id, sizeof id, "srv.%08x", h);
        if (list[i].ms >= 0) snprintf(ms, sizeof ms, ", %d ms", list[i].ms);
        snprintf(detail, sizeof detail, "%s%s%u/%u%s", list[i].region, list[i].region[0] ? ", " : "", (unsigned)list[i].players, (unsigned)list[i].max_players, ms);
        int used = !strcmp(list[i].address, server);
        int got;
        if (MTF_UI_HAS(b, MtfUiBuilder, list_item2) && b->list_item2) {
            MtfUiListItem it = {
                .size = sizeof it, .id = id, .title = list[i].name, .detail = detail,
                .tone = used ? MTF_UI_TONE_OK : MTF_UI_TONE_NORMAL, .actions = used ? NULL : choose, .n_actions = !used,
            };
            got = b->list_item2(b, &it);
        } else {
            got = b->list_item(b, id, list[i].name, detail, NULL, 0, used ? NULL : choose, !used);
        }
        if (got && !used) net_choose(list[i].address);
    }
    if (any) b->list_end(b);
    b->row_text(b, "srv.address", T(K("mtfmp.server.address", "Another server's address")), "https://...", typed, (int)sizeof typed, 0);
    if (typed[0] && b->button(b, "srv.use", T(K("mtfmp.server.use", "Use this server")), MTF_UI_BUTTON_NORMAL)) net_choose(typed);
}

static void account_page(const MtfUiBuilder *b) {
    char server[256], why[256];
    int state = seat_status(server, sizeof server, NULL, 0, why, sizeof why);
    if (b->opened) net_note_set(NULL);
    net_look();
    if (seat_kind() == SEAT_KIND_OWN) own_part(b, server);
    else infinity_part(b);
    server_part(b, server, why, state);
    b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.privacy.p2", "Nothing here contacts Nintendo or Studio servers. Community servers are operated independently.")));
}

// ---- Friends
enum { FRIENDS = 200 };

static void invitations(const MtfUiBuilder *b, Infinity *inf) {
    static InfinityInvite v[8];
    memset(v, 0, sizeof v);
    v[0].size = sizeof v[0];
    int n = infinity_invites(inf, v, 8);
    if (n > 8) n = 8;
    if (n <= 0) return;
    b->section(b, T(K("mtfmp.friends.invitations", "Invitations")));
    b->list_begin(b, "fr.invites", "");
    const char *acts[2] = {T(K("mtfmp.friends.join", "Join")), T(K("mtfmp.friends.decline", "Decline"))};
    for (int i = 0; i < n; i++) {
        char id[80];
        snprintf(id, sizeof id, "inv.%s", v[i].id);
        int got = b->list_item(b, id, v[i].from, v[i].text, NULL, 0, acts, 2);
        if (got == 1) infinity_join(inf, v[i].id);   // INFINITY_EV_PLAY names the server
        else if (got == 2) infinity_invite_dismiss(inf, v[i].id);
    }
    b->list_end(b);
}

static void friends_page(const MtfUiBuilder *b) {
    static ModFriend f[FRIENDS];
    static InfinityFriend theirs[FRIENDS];
    static char add_name[SEATAPI_NAME_MAX + 1], rm_name[SEATAPI_NAME_MAX + 1];
    char server[256];
    int seated = seat_status(server, sizeof server, NULL, 0, NULL, 0) == SEAT_SEATED, own = seat_kind() == SEAT_KIND_OWN, n = 0;
    if (b->opened) {
        net_note_set(NULL);
        rm_name[0] = 0;
    }
    b->section(b, T(K("mtfmp.nav.friends", "Friends")));
    Infinity *inf = own ? NULL : hold();
    if (own) {
        OwnAccount a;
        int in = own_read(server, &a) && a.pin[0] && a.consent;
        memset(&a, 0, sizeof a);
        if (!in) {
            b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.friends.sign_in", "Sign in on the Account page first.")));
            return;
        }
        n = own_friends(server, f, FRIENDS);
    } else if (!inf) {
        say_missing(b);
        return;
    } else if (!net_player(NULL, 0)) {
        b->text(b, MTF_UI_TONE_DIM, T(K("mtfmp.friends.sign_in", "Sign in on the Account page first.")));
        net_release();
        return;
    } else {
        memset(theirs, 0, sizeof theirs);
        theirs[0].size = sizeof theirs[0];
        n = infinity_friends(inf, theirs, FRIENDS);
        if (n > FRIENDS) n = FRIENDS;
        for (int i = 0; i < n; i++) {
            snprintf(f[i].name, sizeof f[i].name, "%s", theirs[i].name);
            snprintf(f[i].game, sizeof f[i].game, "%s", theirs[i].game);
            snprintf(f[i].join, sizeof f[i].join, "%s", theirs[i].join);
            f[i].state = theirs[i].state, f[i].joinable = theirs[i].joinable;
        }
        invitations(b, inf);
    }
    say_note(b);
    name_field(b, "fr.add_name", T(K("mtfmp.friends.add", "Add a friend")), T(K("mtfmp.friends.add_hint", "Enter gamertag")), add_name, (int)sizeof add_name);
    char act_name[32] = "";
    int act = 0;   // 1 add or accept, 2 decline or take back, 3 join, 4 invite
    if (b->button(b, "fr.add_btn", T(K("mtfmp.friends.send", "Send request")), MTF_UI_BUTTON_PRIMARY) && add_name[0]) {
        act = 1;
        snprintf(act_name, sizeof act_name, "%s", add_name);
        add_name[0] = 0;
    }
    static const struct { uint32_t state; const char *list; MtfmpText title; } kAsked[2] = {
        {INFINITY_FRIEND_ASKS_YOU, "fr.in", {K("mtfmp.friends.incoming", "Incoming requests")}},
        {INFINITY_FRIEND_ASKED, "fr.out", {K("mtfmp.friends.outgoing", "Sent requests")}},
    };
    char id[48];
    for (int part = 0; part < 3; part++) {   // who asks, friends, who was asked
        if (part == 1) {
            const char *follow = NULL;
            b->section(b, T(K("mtfmp.friends.list", "Your friends")));
            b->list_begin(b, "fr.list", T(K("mtfmp.friends.empty", "No friends yet.")));
            for (int i = 0; i < n; i++) {
                if (f[i].state > INFINITY_FRIEND_PLAYING) continue;
                const char *acts[2];
                int what[2], k = 0;
                if (f[i].joinable) acts[k] = T(K("mtfmp.friends.join", "Join")), what[k++] = 3;
                else if (inf && seated && f[i].state != INFINITY_FRIEND_OFFLINE) acts[k] = T(K("mtfmp.friends.invite", "Invite")), what[k++] = 4;
                acts[k] = T(K("mtfmp.friends.remove", "Remove")), what[k++] = 5;
                const char *detail = f[i].state == INFINITY_FRIEND_PLAYING ? (f[i].game[0] ? f[i].game : T(K("mtfmp.friends.playing", "Playing")))
                                   : f[i].state == INFINITY_FRIEND_ONLINE ? T(K("mtfmp.friends.online", "Online")) : T(K("mtfmp.friends.offline", "Offline"));
                snprintf(id, sizeof id, "fr.%s", f[i].name);
                int got;
                if (MTF_UI_HAS(b, MtfUiBuilder, list_item2) && b->list_item2) {
                    MtfUiListItem it = {
                        .size = sizeof it, .id = id, .title = f[i].name, .detail = detail,
                        .tone = f[i].state == INFINITY_FRIEND_PLAYING ? MTF_UI_TONE_OK : f[i].state == INFINITY_FRIEND_ONLINE ? MTF_UI_TONE_INFO : MTF_UI_TONE_DIM,
                        .actions = acts, .n_actions = k,
                    };
                    got = b->list_item2(b, &it);
                } else {
                    got = b->list_item(b, id, f[i].name, detail, NULL, 0, acts, k);
                }
                if (got < 1 || got > k) continue;
                if (what[got - 1] == 5) snprintf(rm_name, sizeof rm_name, "%s", f[i].name);
                else act = what[got - 1], follow = f[i].join, snprintf(act_name, sizeof act_name, "%s", f[i].name);
            }
            b->list_end(b);
            if (act == 3 && follow) infinity_join(inf, follow);
            continue;
        }
        int which = part / 2, any = 0;
        for (int i = 0; i < n; i++) {
            if (f[i].state != kAsked[which].state) continue;
            if (!any++) {
                b->section(b, mtfmp_tr(b, kAsked[which].title.key, kAsked[which].title.en));
                b->list_begin(b, kAsked[which].list, "");
            }
            const char *in[2] = {T(K("mtfmp.friends.accept", "Accept")), T(K("mtfmp.friends.decline", "Decline"))};
            const char *out[1] = {T(K("mtfmp.friends.cancel", "Cancel"))};
            snprintf(id, sizeof id, "%s.%s", kAsked[which].list, f[i].name);
            int got = b->list_item(b, id, f[i].name, NULL, NULL, 0, which ? out : in, which ? 1 : 2);
            if (!got) continue;
            act = !which && got == 1 ? 1 : 2;
            snprintf(act_name, sizeof act_name, "%s", f[i].name);
        }
        if (any) b->list_end(b);
    }
    if (rm_name[0]) {
        char q[128];
        mtfmp_trf(b, q, sizeof q, K("mtfmp.friends.remove_q", "Remove {name} from your friends?"), "name", rm_name, NULL);
        const char *ans[1] = {T(K("mtfmp.friends.remove", "Remove"))};
        int r = b->ask(b, "fr.rm_ask", q, NULL, ans, 1, MTF_UI_BUTTON_DANGER);
        if (r == 1) act = 2, snprintf(act_name, sizeof act_name, "%s", rm_name);
        if (r != 0) rm_name[0] = 0;
    }
    if (act == 1 || act == 2) {
        if (own) own_friend(server, act_name, act == 1);
        else if ((act == 1 ? infinity_friend_add(inf, act_name) : infinity_friend_remove(inf, act_name)) < 0)
            net_note_set(T(K("mtfmp.own.name_rule", "3 to 16 letters, digits, _ or -.")));
    }
    if (act == 4) infinity_invite(inf, act_name);
    if (inf) net_release();
}

void ui_friends_badge(void) {
    static InfinityFriend f[FRIENDS];
    InfinityInvite v[8];
    static PlatLock lock = PLAT_LOCK_INIT;
    Infinity *inf = hold();
    if (!inf) return;
    plat_lock(&lock);
    memset(f, 0, sizeof f);
    f[0].size = sizeof f[0];
    int n = infinity_friends(inf, f, FRIENDS), asks = 0;
    for (int i = 0; i < n && i < FRIENDS; i++) asks += f[i].state == INFINITY_FRIEND_ASKS_YOU;
    memset(v, 0, sizeof v);
    v[0].size = sizeof v[0];
    int invites = infinity_invites(inf, v, 8);
    plat_unlock(&lock);
    net_release();
    ui_friends_waiting(asks + (invites > 0 ? invites : 0));
}

void ui_online_pages(const MtfUiBuilder *b, int friends) {
    if (friends) friends_page(b);
    else account_page(b);
}
