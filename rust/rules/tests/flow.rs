//! Phase 5 tests for MTFRecompMP's rules crate on the shared NPLN lobby engine (`lobby::testkit`).
//! Expanded further once Phase 7 live game traces reveal tenant, modes, capacity, and Gamesync documents.

use std::sync::Arc;

use lobby::testkit::*;
use lobby::value::{Fields, Value};
use lobby::{CoreConfig, Policy};
use mtfmp_rules::{Rules, PRODUCT};

fn world(policy: Policy) -> World {
    product::install(PRODUCT);
    World::with_rules(CoreConfig::default(), policy, Arc::new(Rules))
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
