// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! Phase 5 tests for MTFRecompMP's rules crate on the shared NPLN lobby engine (`lobby::testkit`).
//! Expanded further once Phase 7 live game traces reveal tenant, modes, capacity, and Gamesync documents.

use std::sync::Arc;

use lobby::testkit::*;
use lobby::value::{Fields, Value};
use lobby::{CoreConfig, Policy};
use mtfmp_rules::{Rules, PRODUCT};

fn world(policy: Policy) -> World {
    product::install(PRODUCT);
    World::with_rules(CoreConfig::default(), policy, Arc::new(Rules::default()))
}

#[test]
fn scaffold_sign_in_and_create_room() {
    let w = world(Policy::default());
    let mario = sign_in(&w, &dev_ticket("Mario"));
    let (session, _gs) = create_room(&w, &mario, "play");
    assert!(!session.is_empty());
    assert_eq!(w.core.counts()["play"].lobbies, 1);
    assert_eq!(w.core.counts()["play"].players, 1);
}

#[test]
fn two_players_matchmaking_and_gamesync_documents() {
    let policy = Policy { min_start: 2, gather_secs: 0.0, ..Policy::default() };
    let w = world(policy);
    let mut mario = sign_in(&w, &dev_ticket("Mario"));
    let mut luigi = sign_in(&w, &dev_ticket("Luigi"));

    search(&w, &mut mario, "play");
    search(&w, &mut luigi, "play");
    w.advance(1.0);

    let (s_mario, members_m) = assignment(&mut mario).expect("mario assignment");
    let (s_luigi, members_l) = assignment(&mut luigi).expect("luigi assignment");
    assert_eq!(s_mario, s_luigi);
    assert_eq!(members_m.len(), 2);
    assert_eq!(members_l.len(), 2);
    assert!(members_m.contains(&mario.user) && members_m.contains(&luigi.user));

    let r_m = join_session(&w, &mut mario);
    let r_l = join_session(&w, &mut luigi);
    assert_ne!(ussid_of(&r_m), ussid_of(&r_l));

    let fields = Fields::new()
        .with("phase", Value::Int(2))
        .with("court", Value::Str("stadium".into()));
    write(&w, &mario, "docs/match/state", fields, None);

    let read_back = get(&w, &luigi, "docs/match/state").expect("document visible to peer");
    assert_eq!(read_back.get("phase"), Some(&Value::Int(2)));
    assert_eq!(read_back.get("court"), Some(&Value::Str("stadium".into())));

    w.core.connection_closed(mario.gs_conn);
    w.core.connection_closed(mario.conn);
    w.core.connection_closed(luigi.gs_conn);
    w.core.connection_closed(luigi.conn);
    w.advance(6.0);
    assert_eq!(w.core.counts().get("play").map(|c| c.players).unwrap_or(0), 0);
}

#[test]
fn room_host_writes_document_and_cleans_up() {
    let w = world(Policy::default());
    let mut mario = sign_in(&w, &dev_ticket("Mario"));
    let (session, _gs) = create_room(&w, &mario, "room");
    assert!(!session.is_empty());

    let reply = join_session(&w, &mut mario);
    assert!(ussid_of(&reply) >= 0);

    let fields = Fields::new().with("ready", Value::Bool(true));
    write(&w, &mario, "docs/room/meta", fields, None);
    let stored = get(&w, &mario, "docs/room/meta").expect("room doc stored");
    assert_eq!(stored.get("ready"), Some(&Value::Bool(true)));

    w.core.connection_closed(mario.gs_conn);
    w.core.connection_closed(mario.conn);
    w.advance(6.0);
    assert_eq!(w.core.counts().get("room").map(|c| c.players).unwrap_or(0), 0);
}

// What the game sent on 2026-12-16 (version 1.1.1): a room's attributes, and the list's search with no filter set.

const SINGLES: &str = "networkRoomSinglesMatchmakingConfig";
const SEARCH: &str = "networkRoomSearchConfig";

fn room(target: i64) -> Fields {
    let mut f = Fields::new().with("Region", Value::str("infinity")).with("BuildRevision", Value::Int(40021));
    for zero in ["GameMode", "MatchRules", "GameNum", "Tiebreak", "SetNum", "ComLevel", "SpRacket"] {
        f.set(zero, Value::Int(0));
    }
    f.with("DisplayTarget", Value::Int(target)).with("LessThanDisplayTarget", Value::Int(target)).with("OpenMatchRev", Value::Int(64)).with("MaxNum", Value::Int(2))
}

fn list_search(players: i64) -> Fields {
    let mut f = Fields::new().with("SearchRegion", Value::str("infinity")).with("SearchBuildRevision", Value::Int(40021));
    for any in ["SearchComLevel", "SearchSpRacket", "SearchSetNum", "SearchGameNum", "SearchLessThanDisplayTarget", "SearchTiebreak", "SearchMatchRules"] {
        f.set(any, Value::Raw(Vec::new()));
    }
    f.with("SearchOpenMatchRev", Value::Int(64)).with("SearchDisplayTarget", Value::Int(0)).with("SearchGameMode", Value::Int(0)).with("SearchMaxNum", Value::Int(players))
}

#[test]
fn the_list_shows_public_rooms_of_the_players_searched_for() {
    let w = world(Policy::default());
    let mario = sign_in(&w, &dev_ticket("Mario"));
    let luigi = sign_in(&w, &dev_ticket("Luigi"));
    let peach = sign_in(&w, &dev_ticket("Peach"));
    let (public, _) = create_room_with(&w, &mario, SINGLES, &room(0));
    create_room_with(&w, &luigi, SINGLES, &room(1));
    assert_eq!(find_rooms(&w, &peach, SEARCH, &list_search(2)), [public]);
    assert!(find_rooms(&w, &peach, SEARCH, &list_search(4)).is_empty());
    assert!(find_rooms(&w, &peach, SEARCH, &list_search(2).with("SearchMatchRules", Value::Int(1))).is_empty(), "a filter");
    let mut other = list_search(2);
    other.set("SearchBuildRevision", Value::Int(1));
    assert!(find_rooms(&w, &peach, SEARCH, &other).is_empty(), "another version of the game");
}

#[test]
fn a_singles_room_is_for_two_and_shut_during_a_match() {
    let w = world(Policy::default());
    let mut mario = sign_in(&w, &dev_ticket("Mario"));
    let luigi = sign_in(&w, &dev_ticket("Luigi"));
    let peach = sign_in(&w, &dev_ticket("Peach"));
    let (name, _) = create_room_with(&w, &mario, SINGLES, &room(0));
    join_session(&w, &mut mario);
    // The game takes its match's player count from here, and crashed with the 24 of a lobby.
    assert_eq!(get(&w, &mario, "docs/__gs/f").unwrap().get("maxu"), Some(&Value::Int(2)));
    let flags = |open: bool| write(&w, &mario, "docs/__gs/m", Fields::new().with("ip", Value::Bool(open)).with("cp", Value::Bool(open)), Some(&["ip", "cp"]));
    flags(false);
    assert!(find_rooms(&w, &luigi, SEARCH, &list_search(2)).is_empty());
    assert!(join_room(&w, &luigi, &name).is_err());
    flags(true);
    join_room(&w, &luigi, &name).unwrap();
    assert!(join_room(&w, &peach, &name).is_err(), "full");
}

#[test]
fn the_listing_names_the_rooms_by_their_public_setting() {
    for (target, kind) in [(0, "room-public"), (1, "room-friends"), (2, "room-private")] {
        let w = world(Policy::default());
        let mut mario = sign_in(&w, &dev_ticket("Mario"));
        create_room_with(&w, &mario, SINGLES, &room(target));
        join_session(&w, &mut mario);
        let row = || w.core.listing().lobbies[0].clone();
        assert_eq!((row().kind, row().state.as_str(), row().capacity), (kind, "open", 2));
        write(&w, &mario, "docs/__gs/m", Fields::new().with("ip", Value::Bool(false)).with("cp", Value::Bool(false)), Some(&["ip", "cp"]));
        assert_eq!(row().state.as_str(), "in_event");
    }
}
