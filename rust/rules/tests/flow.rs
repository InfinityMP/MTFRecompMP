//! Smoke test for MTFRecompMP's rules crate on the shared NPLN lobby engine (`lobby::testkit`).
//! Expanded in Phase 5 once live game traces reveal tenant, modes, capacity, and Gamesync documents.

use std::sync::Arc;

use lobby::testkit::*;
use lobby::{CoreConfig, Policy};
use mtfmp_rules::{Rules, PRODUCT};

fn world() -> World {
    product::install(PRODUCT);
    World::with_rules(CoreConfig::default(), Policy::default(), Arc::new(Rules))
}

#[test]
fn scaffold_sign_in_and_create_room() {
    let w = world();
    let mario = sign_in(&w, &dev_ticket("Mario"));
    let (session, _gs) = create_room(&w, &mario, "play");
    assert!(!session.is_empty());
    assert_eq!(w.core.counts()["play"].lobbies, 1);
    assert_eq!(w.core.counts()["play"].players, 1);
}
