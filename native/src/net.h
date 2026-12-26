// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// The players' side of online play: Infinity (net.c, over infinity-sdk/include/infinity.h) and the servers that keep
// name-and-PIN accounts of their own (own.c, over the seat server's API). The seat itself is seat.c's.
#ifndef MTFMP_NET_H
#define MTFMP_NET_H

#include "mod.h"
#include "infinity.h"

#include <stdatomic.h>

// ---- net.c: Infinity
void net_start(void);
void net_stop(void);                    // the game ends
// Infinity's library is loaded while the game runs, and is not there when the player deleted it. Between the two calls
// it stays open. NULL: online play with Infinity isn't possible; then don't release.
Infinity *net_hold(void);
void net_release(void);
void *net_library(void);                // for infinity_load, in each source file that calls it
int net_missing(void);                  // 1: the library is not there
// The player's gamertag, when they are signed in and may play. 0: they are not.
int net_player(char *name, size_t cap);
// A pass for this server, waited for until *stop. INFINITY_OK, or an INFINITY_E_* with why, for the player.
int net_pass(const char *server, char *out, size_t cap, const atomic_int *stop, char *why, size_t why_cap);
void net_playing_on(const char *server);   // friends see it and can follow; NULL: nowhere
void net_friends_wanted(const char *names);   // asks each of these to be friends: "Ann, Bob"

// One worker for what waits on the network. arg is freed after the job (malloc's, or NULL). 0: not taken.
int net_post(void (*job)(void *arg), void *arg);
int net_post_text(void (*job)(void *arg), const char *text);

// The servers of this game that Beholder lists.
typedef struct NetServer {
    char name[64], region[20], address[256];
    uint32_t players, max_players, official;
    int ms;                             // how far: -1 not known
} NetServer;
enum { NET_SERVERS = 60 };
void net_look(void);                    // a page shows the list: read it again now and then
int net_servers(NetServer *out, int cap, int *failed);   // official ones first, then the nearest
void net_choose(const char *address);   // the player wants to play there: looks at the server, then takes it
void net_apply(void);                   // seat_apply, on the worker

// What the last question to the network or a server came to, for the page that asked. 0: nothing to say.
int net_note(char *text, size_t cap);
void net_note_set(const char *text);    // NULL: gone

// ---- own.c: a server's own accounts. They stay in the settings where 0.2.x kept them (acct.<key>.*, and pin_name, pin
// and consent18 for the server in use), so an older version finds them again.
typedef struct OwnAccount {
    char name[17], pin[48];
    int consent;                        // to the server's privacy policy, 18 or older
} OwnAccount;
int own_setting(const char *key, const char *env, char *out, size_t cap);   // the environment, else the mod's settings
int own_setting_set(const char *key, const char *value);
// The player's account on this server, never another server's or Infinity's. 1 with a name.
int own_read(const char *server, OwnAccount *out);
// server is the one in use from now on; identity: whose accounts it takes ("" its own).
void own_select(const char *server, const char *identity);
void own_follow(const char *server, const char *identity);   // the same, if server still is the one in use
void own_policy_changed(const char *server);   // what the player accepted is out of date: they are asked again
void own_keep(const char *server, const OwnAccount *account);
void own_forget(const char *server);

// For the pages: each starts a job, and own_view says how it goes.
void own_sign_in(const char *server, const char *name, const char *pin, int create);
void own_accept(const char *server);    // the privacy policy that own_view shows
typedef struct OwnView {
    int busy;
    char new_pin[8];                    // of an account that was made now: to be written down
    const char *policy;                 // the server's privacy policy, "" when it has none; NULL: not read yet. Good
                                        // until the next own_view, which only the pages' thread calls
    uint32_t policy_rev;
} OwnView;
void own_view(const char *server, OwnView *out);

typedef struct ModFriend {
    char name[32], game[48], join[64];
    uint32_t state, joinable;           // INFINITY_FRIEND_*
} ModFriend;
int own_friends(const char *server, ModFriend *out, int cap);
void own_friend(const char *server, const char *name, int add);   // add also accepts; 0 also declines and takes back

// ---- ui_online.c
void ui_online_pages(const MtfUiBuilder *b, int friends);
void ui_friends_badge(void);

#endif
