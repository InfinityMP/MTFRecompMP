// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Seat client: acquires and heartbeats a seat on the chosen server (seatapi.h), fetches its lobby CA certificate
// and lobby endpoint, handles optional privacy/Discord gates, and releases the seat cleanly at exit.
#include "mod.h"
#include "online/account.h"
#include "online/core.h"
#include "plat.h"
#include "seatapi.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_base[256];
static char g_accounts[300];
static char g_name[SEATAPI_NAME_MAX + 1];
static char g_pin[SEATAPI_SECRET_MAX + 1];   // 6-digit PIN or Discord device key (d.<hex>.<hex>)
static PlatLock g_id_lock = PLAT_LOCK_INIT;

static PlatLock g_life = PLAT_LOCK_INIT;
static PlatThread *g_thread;
static atomic_int g_active;
static atomic_int g_ready;
static atomic_int g_stop;
static atomic_int g_taken;
static atomic_int g_ended;
static atomic_int g_consent;
static char g_session_id[80];
static char g_session_key[160];

static int setting(const char *key, const char *env, char *out, size_t cap) {
    out[0] = 0;
    if (env && plat_getenv(env, out, cap) && out[0]) return 1;
    if (g_api && MTF_PLUGIN_HAS(g_api, setting_get) && g_api->setting_get &&
        g_api->setting_get(key, out, cap) && out[0])
        return 1;
    out[0] = 0;
    return 0;
}

static void sleep_unless_stopped(uint32_t ms) {
    for (uint32_t t = 0; t < ms && !atomic_load(&g_stop); t += 100) plat_sleep_ms(100);
}

static int register_name(void) {
    char pin[SEATAPI_PIN_LEN + 1] = "";
    SeatApiResult r = seatapi_register(g_accounts, g_name, pin);
    if (r.status / 100 != 2 || !seatapi_pin_ok(pin)) {
        char detail[280];
        snprintf(detail, sizeof detail, "%d %s: %s", r.status, r.code, r.message);
        mtfmp_notice(10, K("mtfmp.seat.register_failed", "MTFRecompMP: could not register {name} ({detail})"),
                     "name", g_name, "detail", detail, NULL);
        return 0;
    }
    plat_lock(&g_id_lock);
    snprintf(g_pin, sizeof g_pin, "%s", pin);
    plat_unlock(&g_id_lock);
    if (g_api && MTF_PLUGIN_HAS(g_api, setting_set) && g_api->setting_set) g_api->setting_set("pin", pin);
    mtfmp_notice(15, K("mtfmp.seat.registered", "MTFRecompMP: {name} registered. Check your settings/Account page for your PIN."),
                 "name", g_name, NULL);
    mod_log("seat: %s registered", g_name);
    return 1;
}

static void add_friends(void) {
    char list[512];
    if (!setting("friend_add", "MTFMP_FRIEND_ADD", list, sizeof list)) return;
    SeatApiPresence p;
    memset(&p, 0, sizeof p);
    SeatApiResult r = seatapi_sign_in(g_accounts, g_name, g_pin, &p);
    if (r.status / 100 != 2) {
        mod_log("seat: friends sign-in refused (%d %s)", r.status, r.code);
        return;
    }
    if (p.privacy_known && !p.privacy_accepted) {
        char dev[16] = "";
        if (!plat_getenv("MTFMP_CONSENT18", dev, sizeof dev) || strcmp(dev, "1") != 0) {
            mtfmp_notice(10, K("mtfmp.seat.need_consent", "Accept the server's privacy policy first (F1 -> Mods)."), NULL);
            seatapi_presence_end(g_accounts, p.token);
            account_consent_sync(1);
            return;
        }
        r = seatapi_privacy_put(g_accounts, p.token, 1, p.privacy_version);
        mod_log("seat: privacy policy %s accepted via env: HTTP %d", p.privacy_version, r.status);
    }
    int all_sent = 1;
    for (char *tok = list, *next; tok && *tok; tok = next) {
        next = tok + strcspn(tok, ", ");
        if (*next) *next++ = 0;
        else next = NULL;
        if (!*tok) continue;
        if (!seatapi_name_ok(tok)) {
            mod_log("seat: ignoring invalid friend_add name \"%s\"", tok);
            continue;
        }
        r = seatapi_friend_request(g_accounts, p.token, tok);
        if (r.status / 100 != 2) all_sent = 0;
    }
    if (all_sent && g_api && MTF_PLUGIN_HAS(g_api, setting_set) && g_api->setting_set)
        g_api->setting_set("friend_add", "");
    seatapi_presence_end(g_accounts, p.token);
}

static void use_lobby(const char *lobby) {
    char host[128];
    snprintf(host, sizeof host, "%s", lobby);
    unsigned port = 0;
    char *colon = strrchr(host, ':');
    if (colon && !strchr(colon + 1, ']')) {
        port = (unsigned)atoi(colon + 1);
        *colon = 0;
    }
    if (host[0] && online_set_lobby(host, (uint16_t)port))
        mod_log("seat: lobby endpoint set to %s:%u", host, port);
}

static int session_copy(char *sid, size_t icap, char *skey, size_t kcap) {
    plat_lock(&g_id_lock);
    int has = g_session_id[0] != 0;
    if (sid && icap) snprintf(sid, icap, "%s", g_session_id);
    if (skey && kcap) snprintf(skey, kcap, "%s", g_session_key);
    plat_unlock(&g_id_lock);
    return has;
}

static int session_take(char *base, size_t bcap, char *sid, size_t icap, char *skey, size_t kcap) {
    plat_lock(&g_id_lock);
    int has = g_base[0] && g_session_id[0];
    if (has) {
        if (base && bcap) snprintf(base, bcap, "%s", g_base);
        if (sid && icap) snprintf(sid, icap, "%s", g_session_id);
        if (skey && kcap) snprintf(skey, kcap, "%s", g_session_key);
        g_session_id[0] = 0;
        g_session_key[0] = 0;
    }
    plat_unlock(&g_id_lock);
    return has;
}

static int take_lobby_ca(void) {
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    SeatApiResult r = seatapi_status(g_base, &st);
    int ok = 0;
    if (r.status == 200) {
        g_cfg.nat_port = (uint16_t)st.nat_port;
        ok = online_set_ca(st.lobby_ca);
        if (!ok) mod_log("seat: %s returned status without lobbyCa", g_base);
        int has_session = session_copy(NULL, 0, NULL, 0);
        if (!has_session && st.lobby[0]) use_lobby(st.lobby);
    } else {
        mod_log("seat: GET /seat/v1/status failed (%d %s)", r.status, r.code);
    }
    free(st.lobby_ca);
    return r.status == 200 && ok;
}

static int seated(const SeatApiView *v) {
    if (atomic_load(&g_ready)) return 1;
    if (!take_lobby_ca()) return 0;
    snprintf(g_cfg.ticket, sizeof g_cfg.ticket, "%s", v->ticket);
    if (v->ticket_lobby[0]) use_lobby(v->ticket_lobby);
    atomic_store(&g_ready, 1);
    mod_log("seat: seated as %s (ticket %u bytes)", g_name, (unsigned)strlen(v->ticket));
    return 1;
}

static void seat_thread(void *arg) {
    (void)arg;
    if (!g_pin[0] && !register_name()) {
        atomic_store(&g_ended, 1);
        return;
    }
    add_friends();
    uint32_t backoff = 5000;
    uint64_t friends_at = plat_ms() + 60000;
    uint64_t identity_at = 0;
    while (!atomic_load(&g_stop)) {
        if (plat_ms() >= friends_at) {
            add_friends();
            friends_at = plat_ms() + 60000;
        }
        char sid[80], skey[160];
        int has_session = session_copy(sid, sizeof sid, skey, sizeof skey);
        if (has_session && seatapi_is_identity(g_accounts) && plat_ms() >= identity_at) {
            char tok[SEATAPI_TOKEN_MAX + 1];
            SeatApiResult t = seatapi_identity_token_for(g_accounts, g_name, g_pin, g_base, tok, sizeof tok);
            if (t.status == 200) t = seatapi_session_identity(g_base, sid, skey, tok);
            memset(tok, 0, sizeof tok);
            if (t.status / 100 != 2) mod_log("seat: identity renewal failed (%d %s)", t.status, t.code);
            identity_at = plat_ms() + (t.status / 100 == 2 ? 300000 : 60000);
        }
        SeatApiView v;
        memset(&v, 0, sizeof v);
        int joining = !has_session;
        atomic_store(&g_consent, 0);
        SeatApiResult r = joining ? seatapi_join_account(g_base, g_accounts, g_name, g_pin, &v)
                                  : seatapi_poll(g_base, sid, skey, &v);
        memset(skey, 0, sizeof skey);
        int unaccepted = r.status == 403 && !strcmp(r.code, "PRIVACY_REQUIRED");
        if (!unaccepted) atomic_store(&g_ended, 0);
        if (r.status / 100 != 2) {
            int token_refused = joining && r.status == 401 && !strcmp(r.code, "TOKEN_INVALID");
            if (r.status == 403 && !strcmp(r.code, "DISCORD_REQUIRED")) {
                online_core_discord_required();
                atomic_store(&g_ended, 1);
                return;
            }
            if (unaccepted) {
                if (!atomic_exchange(&g_ended, 1)) {
                    mod_log("seat: server requires privacy consent first");
                    mtfmp_notice(10, K("mtfmp.seat.need_consent", "Accept the server's privacy policy first (F1 -> Mods)."), NULL);
                }
                uint64_t again = plat_ms() + 60000;
                for (int asked = 0; !atomic_load(&g_stop) && !atomic_load(&g_consent) && plat_ms() < again; plat_sleep_ms(100)) {
                    if (!asked) asked = account_consent_sync(1);
                }
                if (atomic_load(&g_consent)) atomic_store(&g_ended, 0);
                continue;
            }
            if (!token_refused && (r.status == 401 || r.status == 403)) {
                mtfmp_notice(10, K("mtfmp.seat.refused", "MTFRecompMP: server refused {name} ({detail})"),
                             "name", g_name, "detail", r.message[0] ? r.message : r.code, NULL);
                atomic_store(&g_ended, 1);
                return;
            }
            if (r.status == 404 || r.status == 410) {
                plat_lock(&g_id_lock);
                g_session_id[0] = 0;
                g_session_key[0] = 0;
                plat_unlock(&g_id_lock);
                has_session = 0;
            }
            mod_log("seat: %s failed (%d %s), retrying in %u s",
                    has_session ? "poll" : "join", r.status, r.code, (unsigned)(backoff / 1000));
            sleep_unless_stopped(r.retry_after > 0 ? (uint32_t)r.retry_after * 1000 : backoff);
            backoff = backoff * 2 > 120000 ? 120000 : backoff * 2;
            continue;
        }
        backoff = 5000;
        if (joining) identity_at = plat_ms() + 300000;
        if (!atomic_load(&g_stop) && (v.session_id[0] || v.session_key[0])) {
            plat_lock(&g_id_lock);
            if (v.session_id[0]) snprintf(g_session_id, sizeof g_session_id, "%s", v.session_id);
            if (v.session_key[0]) snprintf(g_session_key, sizeof g_session_key, "%s", v.session_key);
            plat_unlock(&g_id_lock);
        }
        if (!strcmp(v.state, "seated") && v.ticket[0]) {
            if (!seated(&v)) {
                sleep_unless_stopped(2000);
                continue;
            }
        } else if (!atomic_load(&g_ready)) {
            mod_log("seat: queued (%d of %d seats)", v.position, v.seats_total);
        }
        sleep_unless_stopped(v.next_poll_ms > 0 ? (uint32_t)v.next_poll_ms : 10000);
    }
    char base[256], sid[80], skey[160];
    if (session_take(base, sizeof base, sid, sizeof sid, skey, sizeof skey)) {
        seatapi_leave(base, sid, skey);
        memset(skey, 0, sizeof skey);
    }
}

static int start_locked(int quiet) {
    char seat[256], base[256], name[SEATAPI_NAME_MAX + 1], pin[SEATAPI_SECRET_MAX + 1];
    if (!setting("seat", "MTFMP_SEAT", seat, sizeof seat)) return 0;
    if (!seatapi_base(seat, base, sizeof base)) {
        mod_log("seat: \"%s\" is not a valid seat server address", seat);
        return 0;
    }
    setting("pin_name", "MTFMP_PIN_NAME", name, sizeof name);
    setting("pin", "MTFMP_PIN", pin, sizeof pin);
    if (!seatapi_name_ok(name)) {
        if (!quiet) {
            mtfmp_notice(10, K("mtfmp.seat.choose_tag", "MTFRecompMP: choose a gamertag first (F1 -> Mods)."), NULL);
        }
        return 0;
    }
    if (pin[0] && !seatapi_pin_ok(pin)) {
        if (!quiet) {
            mtfmp_notice(10, K("mtfmp.seat.pin_bad", "MTFRecompMP: saved PIN/secret in settings is invalid."), NULL);
        }
        return 0;
    }
    char identity[256], accounts[300];
    setting("identity", "MTFMP_IDENTITY", identity, sizeof identity);
    if (!seatapi_accounts_base(base, identity, accounts, sizeof accounts))
        snprintf(accounts, sizeof accounts, "%s", base);
    plat_lock(&g_id_lock);
    snprintf(g_base, sizeof g_base, "%s", base);
    snprintf(g_accounts, sizeof g_accounts, "%s", accounts);
    snprintf(g_name, sizeof g_name, "%s", name);
    snprintf(g_pin, sizeof g_pin, "%s", pin);
    g_session_id[0] = 0;
    g_session_key[0] = 0;
    plat_unlock(&g_id_lock);
    memset(pin, 0, sizeof pin);

    atomic_store(&g_ready, 0);
    atomic_store(&g_stop, 0);
    atomic_store(&g_ended, 0);
    seatapi_set_mod_version(MTFMP_VERSION);
    g_thread = plat_thread_new(seat_thread, NULL);
    if (!g_thread) {
        mod_log("seat: failed to start seat thread");
        return 0;
    }
    atomic_store(&g_active, 1);
    mod_log("seat: joining %s as %s%s", g_base, g_name, g_pin[0] ? "" : " (registering)");
    return 1;
}

static void stop_locked(void) {
    if (!g_thread) return;
    atomic_store(&g_stop, 1);
    plat_thread_join(g_thread);
    g_thread = NULL;
    atomic_store(&g_active, 0);
}

int seat_start(void) {
    plat_lock(&g_life);
    int r = g_thread ? 1 : start_locked(0);
    plat_unlock(&g_life);
    return r;
}

void seat_stop(void) {
    plat_lock(&g_life);
    stop_locked();
    plat_unlock(&g_life);
}

void seat_exit(void) {
    atomic_store(&g_stop, 1);
    atomic_store(&g_active, 0);
    char base[256], sid[80], skey[160];
    if (session_take(base, sizeof base, sid, sizeof sid, skey, sizeof skey)) {
        seatapi_set_timeout_ms(800);
        seatapi_leave(base, sid, skey);
        seatapi_set_timeout_ms(0);
        memset(skey, 0, sizeof skey);
    }
}

int seat_apply(void) {
    char seat[256] = "", base[256] = "", name[SEATAPI_NAME_MAX + 1] = "", pin[SEATAPI_SECRET_MAX + 1] = "";
    char identity[256] = "", accounts[300] = "";
    if (setting("seat", "MTFMP_SEAT", seat, sizeof seat) && seatapi_base(seat, base, sizeof base)) {
        setting("pin_name", "MTFMP_PIN_NAME", name, sizeof name);
        setting("pin", "MTFMP_PIN", pin, sizeof pin);
        setting("identity", "MTFMP_IDENTITY", identity, sizeof identity);
        if (!seatapi_accounts_base(base, identity, accounts, sizeof accounts))
            snprintf(accounts, sizeof accounts, "%s", base);
    }

    plat_lock(&g_life);
    if (atomic_load(&g_taken) || online_lobby_fixed()) {
        memset(pin, 0, sizeof pin);
        plat_unlock(&g_life);
        return 0;
    }
    if (g_thread && !atomic_load(&g_ended) && base[0] && seatapi_name_ok(name)) {
        plat_lock(&g_id_lock);
        int same = !strcmp(g_base, base) && !strcmp(g_accounts, accounts) &&
                   !strcmp(g_name, name) && !strcmp(g_pin, pin);
        plat_unlock(&g_id_lock);
        if (same) {
            memset(pin, 0, sizeof pin);
            plat_unlock(&g_life);
            return 0;
        }
    }
    memset(pin, 0, sizeof pin);
    stop_locked();
    g_cfg.ticket[0] = 0;
    atomic_store(&g_ready, 0);
    start_locked(1);
    plat_unlock(&g_life);
    return 1;
}

void seat_consent_given(void) { atomic_store(&g_consent, 1); }

int seat_ticket_wait(int ms) {
    plat_lock(&g_life);
    atomic_store(&g_taken, 1);
    int active = atomic_load(&g_active);
    plat_unlock(&g_life);
    if (!active) return 0;
    int away = mtfmp_core_away();
    for (int t = 0; t < ms && !atomic_load(&g_ready) && !atomic_load(&g_stop) && !atomic_load(&g_ended); t += 50)
        plat_sleep_ms(50);
    mtfmp_core_back(&away);
    return atomic_load(&g_ready);
}

int seat_gamertag(char *out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    plat_lock(&g_id_lock);
    if (g_name[0]) snprintf(out, cap, "%s", g_name);
    plat_unlock(&g_id_lock);
    if (out[0]) return 1;
    char seat[256] = "";
    if (!setting("seat", "MTFMP_SEAT", seat, sizeof seat)) return 0;
    if (!setting("pin_name", "MTFMP_PIN_NAME", out, cap)) return 0;
    return out[0] != 0;
}

int seat_credentials(char *server, size_t scap, char *accounts, size_t acap,
                     char *name, size_t ncap, char *pin, size_t pcap) {
    if (!atomic_load(&g_ready)) return 0;
    plat_lock(&g_id_lock);
    int ok = g_base[0] && g_name[0] && g_pin[0];
    if (ok) {
        if (server && scap) snprintf(server, scap, "%s", g_base);
        if (accounts && acap) snprintf(accounts, acap, "%s", g_accounts[0] ? g_accounts : g_base);
        if (name && ncap) snprintf(name, ncap, "%s", g_name);
        if (pin && pcap) snprintf(pin, pcap, "%s", g_pin);
    }
    plat_unlock(&g_id_lock);
    return ok;
}

int seat_status(char *base, size_t bcap, char *name, size_t ncap) {
    int st = !atomic_load(&g_active) ? SEAT_NONE
           : atomic_load(&g_ready) ? SEAT_SEATED
           : atomic_load(&g_ended) ? SEAT_REFUSED
           : SEAT_WAITING;
    plat_lock(&g_id_lock);
    if (base && bcap) snprintf(base, bcap, "%s", g_base);
    if (name && ncap) snprintf(name, ncap, "%s", g_name);
    plat_unlock(&g_id_lock);
    return st;
}
