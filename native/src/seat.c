// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
// Seat client: takes and keeps a seat on the chosen server (seatapi.h), as the player's Infinity account, or with an
// account of the server's own where it keeps those (net.h); fetches its lobby's address and certificate; and gives the
// seat back at exit.
#include "net.h"
#include "plat.h"
#include "seatapi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_base[256];
static char g_name[32];                    // who is seated, or was last
static OwnAccount g_own;                   // on a server with accounts of its own: who asks for the seat
static atomic_int g_consent;               // and whether they accepted its privacy policy
static PlatLock g_id_lock = PLAT_LOCK_INIT;

static PlatLock g_life = PLAT_LOCK_INIT;
static PlatThread *g_thread;
static atomic_int g_state;                 // SEAT_*
static atomic_int g_stop;
static atomic_int g_exiting;               // the game ends: nobody asks for a seat any more
static atomic_int g_taken;                 // the game has begun to go online: the server stays
static atomic_int g_kind;                  // SEAT_KIND_*
static char g_why[256];                    // why the server, or Infinity, said no
static char g_session_id[80];
static char g_session_key[160];

#ifdef MTFMP_TESTING
#define REFUSED_AGAIN_MS 2000   // a test sees more than one answer
#else
#define REFUSED_AGAIN_MS 60000
#endif

static void sleep_unless_stopped(uint32_t ms) {
    for (uint32_t t = 0; t < ms && !atomic_load(&g_stop); t += 100) plat_sleep_ms(100);
}

static void set_state(int state) {
    if (atomic_exchange(&g_state, state) != state) ui_invalidate();
}

static void set_name(const char *name) {
    plat_lock(&g_id_lock);
    snprintf(g_name, sizeof g_name, "%s", name);
    plat_unlock(&g_id_lock);
}

// The server, or Infinity, does not let this player in: said once, and shown until it changes.
static void refused(const char *why) {
    plat_lock(&g_id_lock);
    int again = atomic_load(&g_state) == SEAT_REFUSED && !strcmp(g_why, why);
    snprintf(g_why, sizeof g_why, "%s", why);
    plat_unlock(&g_id_lock);
    if (again) return;
    mtfmp_notice(10, K("mtfmp.seat.refused", "MTFRecompMP: server refused {name} ({detail})"), "name", g_name, "detail", why, NULL);
    set_state(SEAT_REFUSED);
}

// An account of the server's own with a name and no PIN yet: a developer's, from the environment.
static int register_name(void) {
    char pin[SEATAPI_PIN_LEN + 1] = "";
    SeatApiResult r = seatapi_register(g_base, g_own.name, pin);
    if (r.status / 100 != 2 || !seatapi_pin_ok(pin)) {
        char detail[280];
        snprintf(detail, sizeof detail, "%d %s: %s", r.status, r.code, r.message);
        refused(detail);
        return 0;
    }
    snprintf(g_own.pin, sizeof g_own.pin, "%s", pin);
    own_keep(g_base, &g_own);
    mod_log("seat: %s registered", g_own.name);
    return 1;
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
        snprintf(base, bcap, "%s", g_base);
        snprintf(sid, icap, "%s", g_session_id);
        snprintf(skey, kcap, "%s", g_session_key);
        g_session_id[0] = 0;
        g_session_key[0] = 0;
    }
    plat_unlock(&g_id_lock);
    return has;
}

// Asks the server who it is: whose accounts it takes, its lobby, and the certificate that the lobby answers with. 0: no
// answer that will do.
static int look_at_server(void) {
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    SeatApiResult r = seatapi_status(g_base, &st);
    int ok = r.status == 200;
    if (!ok) mod_log("seat: GET /seat/v1/status failed (%d %s)", r.status, r.code);
    if (ok && atomic_load(&g_state) != SEAT_SEATED) {
        g_cfg.nat_port = (uint16_t)st.nat_port;
        ok = online_set_ca(st.lobby_ca);
        if (!ok) mod_log("seat: %s returned status without lobbyCa", g_base);
        if (ok && st.lobby[0]) use_lobby(st.lobby);
    }
    if (ok) {
        char seat[256], chosen[256], identity[256], theirs[256] = "";
        if (st.identity[0]) seatapi_base(st.identity, theirs, sizeof theirs);
        // It takes other accounts than the settings say, as after it moved to Infinity's
        if (own_setting("seat", NULL, seat, sizeof seat) && seatapi_base(seat, chosen, sizeof chosen) && !strcmp(chosen, g_base)) {
            own_setting("identity", NULL, identity, sizeof identity);
            if (strcmp(identity, theirs)) own_follow(g_base, theirs);
        }
        atomic_store(&g_kind, theirs[0] ? SEAT_KIND_INFINITY : SEAT_KIND_OWN);
    }
    free(st.lobby_ca);
    return ok;
}

static void seated(const SeatApiView *v) {
    if (atomic_load(&g_state) == SEAT_SEATED) return;
    snprintf(g_cfg.ticket, sizeof g_cfg.ticket, "%s", v->ticket);
    if (v->ticket_lobby[0]) use_lobby(v->ticket_lobby);
    set_state(SEAT_SEATED);
    if (atomic_load(&g_kind) == SEAT_KIND_INFINITY) net_playing_on(g_base);
    mod_log("seat: seated as %s (ticket %u bytes)", g_name, (unsigned)strlen(v->ticket));
}

// Waits until the player could try: 1. 0: stopped. Once the game is online it has its ticket and its id in one name, and
// somebody else has to wait for its next start.
static int wait_for_player(void) {
    uint64_t from = plat_ms();   // Infinity reads who is signed in just after it started
    while (!atomic_load(&g_stop)) {
        char name[32];
        if (net_player(name, sizeof name) && (!atomic_load(&g_taken) || !strcmp(name, g_name))) {
            set_name(name);
            return 1;
        }
        if (plat_ms() - from > 2000) set_state(SEAT_NO_PLAYER);
        plat_sleep_ms(100);
    }
    return 0;
}

// Asks for a seat. 0: not asked, and it is not the server's answer that r would hold.
static int join(SeatApiView *v, SeatApiResult *r) {
    if (atomic_load(&g_kind) == SEAT_KIND_OWN) {
        if (!g_own.name[0] || !atomic_load(&g_consent)) {   // seat_apply starts over once there is a name
            set_state(SEAT_NO_PLAYER);
            for (int t = 0; t < 60000 && !atomic_load(&g_stop) && !(g_own.name[0] && atomic_load(&g_consent)); t += 100) plat_sleep_ms(100);
            return 0;
        }
        set_name(g_own.name);
        if (!g_own.pin[0] && !register_name()) {
            sleep_unless_stopped(60000);
            return 0;
        }
        if (atomic_load(&g_state) == SEAT_NO_PLAYER) set_state(SEAT_WAITING);   // a refusal stays until the answer is another
        *r = seatapi_join(g_base, g_own.name, g_own.pin, v);
        return 1;
    }
    if (!wait_for_player()) return 0;
    if (atomic_load(&g_state) == SEAT_NO_PLAYER) set_state(SEAT_WAITING);
    char pass[INFINITY_MAX_PASS], why[256] = "";
    int e = net_pass(g_base, pass, sizeof pass, &g_stop, why, sizeof why);
    if (e != INFINITY_OK) {
        if (e == INFINITY_E_UPDATE)
            refused(why[0] ? why : mod_tr(K("mtfmp.seat.old", "This version of MTFRecompMP is too old. Update it to play online.")));
        else if (e == INFINITY_E_REFUSED)
            refused(why[0] ? why : mod_tr(K("mtfmp.seat.infinity_no", "Infinity doesn't let you play on this server.")));
        else if (!atomic_load(&g_stop)) mod_log("seat: no pass (%d %s)", e, why);
        sleep_unless_stopped(e == INFINITY_E_REFUSED ? 30000 : 5000);
        return 0;
    }
    *r = seatapi_join_token(g_base, pass, v);
    memset(pass, 0, sizeof pass);
    return 1;
}

static void renew_identity(const char *sid, const char *skey, uint64_t *at) {
    char pass[INFINITY_MAX_PASS], why[256] = "";
    int e = net_pass(g_base, pass, sizeof pass, &g_stop, why, sizeof why);
    SeatApiResult r = {0};
    if (e == INFINITY_OK) r = seatapi_session_identity(g_base, sid, skey, pass);
    memset(pass, 0, sizeof pass);
    int ok = r.status / 100 == 2;
    if (!ok && !atomic_load(&g_stop)) mod_log("seat: identity renewal failed (%d, %d %s)", e, r.status, r.code);
    *at = plat_ms() + (ok ? 300000 : 60000);
}

static void session_drop(void) {
    plat_lock(&g_id_lock);
    g_session_id[0] = 0;
    g_session_key[0] = 0;
    plat_unlock(&g_id_lock);
}

static void seat_thread(void *arg) {
    (void)arg;
    uint32_t backoff = 5000;
    uint64_t identity_at = 0, friends_at = 0;
    while (!atomic_load(&g_stop)) {
        char sid[80], skey[160], wanted[512];
        int has_session = session_copy(sid, sizeof sid, skey, sizeof skey);
        int joining = !has_session;
        if (joining && !look_at_server()) {
            sleep_unless_stopped(backoff);
            backoff = backoff * 2 > 120000 ? 120000 : backoff * 2;
            continue;
        }
        int infinity = atomic_load(&g_kind) == SEAT_KIND_INFINITY;
        if (infinity && plat_ms() >= friends_at && net_player(NULL, 0)) {
            if (own_setting("friend_add", "MTFMP_FRIEND_ADD", wanted, sizeof wanted)) {
                net_friends_wanted(wanted);
                own_setting_set("friend_add", NULL);
            }
            friends_at = plat_ms() + 60000;
        }
        if (has_session && infinity && plat_ms() >= identity_at) renew_identity(sid, skey, &identity_at);
        SeatApiView v;
        SeatApiResult r = {0};
        memset(&v, 0, sizeof v);
        if (!joining) r = seatapi_poll(g_base, sid, skey, &v);
        else if (!join(&v, &r)) continue;
        memset(skey, 0, sizeof skey);
        if (r.status / 100 != 2) {
            const char *why = r.message[0] ? r.message : r.code;
            if (!infinity && r.status == 403 && !strcmp(r.code, "PRIVACY_REQUIRED")) {   // its policy is another one now
                mod_log("seat: the server wants its privacy policy accepted");
                session_drop();
                atomic_store(&g_consent, 0);
                own_policy_changed(g_base);
                set_state(SEAT_NO_PLAYER);
                mtfmp_notice(10, K("mtfmp.seat.need_consent", "Accept the server's privacy policy first (F1 -> Mods)."), NULL);
                continue;
            }
            if (joining && (r.status == 401 || r.status == 403)) {
                // An account of its own that it does not take stays like that until the player does something about it.
                // Infinity's: a pass may have come out of date, and a ban or a missing consent end elsewhere.
                refused(why);
                sleep_unless_stopped(infinity && r.status == 401 ? 10000 : REFUSED_AGAIN_MS);
                continue;
            }
            if (r.status == 401 || r.status == 403) refused(why);
            if (r.status == 401 || r.status == 403 || r.status == 404 || r.status == 410) session_drop();
            mod_log("seat: %s failed (%d %s), retrying in %u s", joining ? "join" : "poll", r.status, r.code, (unsigned)(backoff / 1000));
            sleep_unless_stopped(r.retry_after > 0 ? (uint32_t)r.retry_after * 1000 : backoff);
            backoff = backoff * 2 > 120000 ? 120000 : backoff * 2;
            continue;
        }
        backoff = 5000;
        if (joining) identity_at = plat_ms() + 300000;
        if (v.session_id[0] || v.session_key[0]) {
            plat_lock(&g_id_lock);
            if (v.session_id[0]) snprintf(g_session_id, sizeof g_session_id, "%s", v.session_id);
            if (v.session_key[0]) snprintf(g_session_key, sizeof g_session_key, "%s", v.session_key);
            plat_unlock(&g_id_lock);
        }
        if (!strcmp(v.state, "seated") && v.ticket[0]) {
            seated(&v);
        } else if (atomic_load(&g_state) != SEAT_SEATED) {
            set_state(SEAT_WAITING);
            mod_log("seat: queued (%d of %d seats)", v.position, v.seats_total);
        }
        sleep_unless_stopped(v.next_poll_ms > 0 ? (uint32_t)v.next_poll_ms : 10000);
    }
    char base[256], sid[80], skey[160];
    if (session_take(base, sizeof base, sid, sizeof sid, skey, sizeof skey)) {
        seatapi_leave(base, sid, skey);
        memset(skey, 0, sizeof skey);
    }
    net_playing_on(NULL);
}

static int start_locked(void) {
    char seat[256], base[256];
    if (!own_setting("seat", "MTFMP_SEAT", seat, sizeof seat)) return 0;
    if (!seatapi_base(seat, base, sizeof base)) {
        mod_log("seat: \"%s\" is not a valid seat server address", seat);
        return 0;
    }
    OwnAccount own;
    own_read(base, &own);
    char name[32] = "";
    net_player(name, sizeof name);
    plat_lock(&g_id_lock);
    snprintf(g_base, sizeof g_base, "%s", base);
    snprintf(g_name, sizeof g_name, "%s", name);
    g_own = own;
    g_why[0] = 0;
    g_session_id[0] = 0;
    g_session_key[0] = 0;
    plat_unlock(&g_id_lock);
    atomic_store(&g_consent, own.consent);
    memset(&own, 0, sizeof own);

    atomic_store(&g_stop, 0);
    if (atomic_load(&g_exiting)) {   // after the line above, as seat_exit sets both the other way round
        atomic_store(&g_stop, 1);
        return 0;
    }
    atomic_store(&g_kind, SEAT_KIND_UNKNOWN);
    set_state(SEAT_WAITING);
    seatapi_set_mod_version(MTFMP_VERSION);
    g_thread = plat_thread_new(seat_thread, NULL);
    if (!g_thread) {
        mod_log("seat: failed to start seat thread");
        set_state(SEAT_NONE);
        return 0;
    }
    mod_log("seat: joining %s", g_base);
    return 1;
}

static void stop_locked(void) {
    if (!g_thread) return;
    atomic_store(&g_stop, 1);
    plat_thread_join(g_thread);
    g_thread = NULL;
    set_state(SEAT_NONE);
}

int seat_start(void) {
    plat_lock(&g_life);
    int r = g_thread ? 1 : start_locked();
    plat_unlock(&g_life);
    return r;
}

void seat_stop(void) {
    plat_lock(&g_life);
    stop_locked();
    plat_unlock(&g_life);
}

void seat_exit(void) {
    atomic_store(&g_exiting, 1);
    atomic_store(&g_stop, 1);
    char base[256], sid[80], skey[160];
    if (session_take(base, sizeof base, sid, sizeof sid, skey, sizeof skey)) {
        seatapi_set_timeout_ms(800);
        seatapi_leave(base, sid, skey);
        seatapi_set_timeout_ms(0);
        memset(skey, 0, sizeof skey);
    }
}

// Whether the seat that is held, or asked for, is still the one the player wants.
static int still_right(void) {
    char seat[256], base[256], name[32];
    if (!g_thread || !own_setting("seat", "MTFMP_SEAT", seat, sizeof seat) || !seatapi_base(seat, base, sizeof base) || strcmp(base, g_base))
        return 0;
    int kind = atomic_load(&g_kind), state = atomic_load(&g_state);
    if (kind == SEAT_KIND_OWN) {
        OwnAccount own;
        own_read(base, &own);
        int same = !strcmp(own.name, g_own.name) && !strcmp(own.pin, g_own.pin);
        if (same) atomic_store(&g_consent, own.consent);   // the thread itself waits for that
        memset(&own, 0, sizeof own);
        return same;
    }
    // Infinity's: the thread itself waits for a player
    if (state == SEAT_NO_PLAYER || kind == SEAT_KIND_UNKNOWN) return 1;
    // One who was refused is asked for again by the thread
    return net_player(name, sizeof name) && !strcmp(name, g_name);
}

int seat_apply(void) {
    plat_lock(&g_life);
    int r = 0;
    if (online_lobby_fixed()) {
    } else if (still_right()) {
    } else if (atomic_load(&g_taken)) {
        r = -1;
    } else {
        stop_locked();
        g_cfg.ticket[0] = 0;
        start_locked();
        r = 1;
    }
    plat_unlock(&g_life);
    return r;
}

int seat_ticket_wait(int ms) {
    int away = mtfmp_core_away();
    for (int t = 0; t < ms && atomic_load(&g_state) == SEAT_WAITING; t += 50) plat_sleep_ms(50);
    plat_lock(&g_life);
    int seated_now = atomic_load(&g_state) == SEAT_SEATED;
    if (seated_now) atomic_store(&g_taken, 1);   // its ticket is the one the game takes: from here on the server stays
    plat_unlock(&g_life);
    mtfmp_core_back(&away);
    return seated_now;
}

int seat_gamertag(char *out, size_t cap) {
    if (!out || !cap) return 0;
    plat_lock(&g_id_lock);
    snprintf(out, cap, "%s", g_name[0] ? g_name : g_own.name);
    plat_unlock(&g_id_lock);
    return out[0] != 0;
}

int seat_kind(void) { return atomic_load(&g_kind); }

int seat_status(char *base, size_t bcap, char *name, size_t ncap, char *why, size_t wcap) {
    plat_lock(&g_id_lock);
    if (base && bcap) snprintf(base, bcap, "%s", g_base);
    if (name && ncap) snprintf(name, ncap, "%s", g_name);
    if (why && wcap) snprintf(why, wcap, "%s", g_why);
    plat_unlock(&g_id_lock);
    return atomic_load(&g_state);
}