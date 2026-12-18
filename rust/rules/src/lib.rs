// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! The game on the shared NPLN engine: MTFRecompMP's identity ([`PRODUCT`]) and the game's rules ([`Rules`]).
//!
//! Every `GameRules` method has the answer of a game with no rules of its own (npln/rust/lobby/src/rules.rs). Add a
//! method only when the game's traffic shows it needs one, with a `lobby::testkit` test in tests/.

use lobby::value::{Fields, Value};
use std::sync::Arc;

use lobby::rules::{MatchGroup, Search};
use lobby::{NoSessionRules, SessionRules};
use lobby::GameRules;

pub mod ranked;
pub mod store;

/// MTFRecompMP's names: seat tickets start with `mtf1.`, the server reads `MTFMP_*` and keeps its files
/// in `mtfmp-data`. Beholder and the Identity Provider know the game as `mtfrecompmp`.
pub const PRODUCT: product::Product = product::Product {
    name: "MTFRecompMP",
    id: "mtfmp",
    game: "mtfrecompmp",
    ticket_prefix: "mtf1",
    env_prefix: "MTFMP",
    version: env!("CARGO_PKG_VERSION"),
};

/// Whether a searched value is the empty one ("Any" in the game's filters).
fn is_any(value: &Value) -> bool {
    matches!(value, Value::Raw(raw) if raw.is_empty())
}

/// The game's rules.
#[derive(Clone, Debug, Default)]
pub struct Rules {
    ranked: Arc<store::Store>,
}

impl Rules {
    /// With the players' ranked profiles of `ranked` ([`store::for_command`]).
    pub fn new(ranked: store::Store) -> Self {
        Self { ranked: Arc::new(ranked) }
    }
}

impl GameRules for Rules {
    // At sign-in the game sends its own user a "DeviceId" message and goes no further until a receipt for it comes
    // back. Its handler ignores its own device's id; another's means the account is in use elsewhere.
    fn own_messages_return(&self) -> bool {
        true
    }

    // The game takes the nearest region for a room's attributes and crashes when there is none.
    fn latency_region(&self) -> Option<&str> {
        Some("infinity")
    }

    // A search names each attribute of a room with "Search" before it; an empty value takes any. The list makes one
    // search for rooms of two and one for rooms of four.
    fn search_finds(&self, _config: &str, wanted: &Fields, room: &Fields, _players: usize) -> bool {
        wanted.0.iter().all(|(name, value)| match name.strip_prefix("Search") {
            Some(attribute) => is_any(value) || room.get(attribute) == Some(value),
            None => true,
        })
    }

    // The host writes both false at a match's start and true again when the room is back.
    fn room_open(&self, _mode: &str, meta: &Fields) -> bool {
        ["ip", "cp"].iter().all(|flag| meta.get(flag) != Some(&Value::Bool(false)))
    }

    // The room's "Public" setting: Yes, Friends, No. Singles or doubles is in the room's size.
    fn room_kind(&self, _mode: &str, attributes: &Fields) -> &'static str {
        match attributes.get("DisplayTarget").and_then(Value::as_int) {
            Some(0) => "room-public",
            Some(1) => "room-friends",
            _ => "room-private",
        }
    }

    // The match settings count a player for every place of the room.
    fn room_capacity(&self, _mode: &str, attributes: &Fields) -> Option<usize> {
        attributes.get("MaxNum")?.as_int().and_then(|n| usize::try_from(n).ok()).filter(|n| *n > 0)
    }

    /// The four ranked modes search under one config; the game's number of the mode and its players are the player's.
    fn match_group(&self, mode: &str, attributes: &Fields) -> Option<MatchGroup> {
        ranked::match_group(mode, attributes)
    }

    fn search_over(&self, mode: &str, search: &Search) -> bool {
        mode == ranked::CONFIG && ranked::search_over(search)
    }

    fn session(&self, lobby: &str, mode: &str, _build: Option<&'static str>) -> Box<dyn SessionRules> {
        if mode == ranked::CONFIG {
            Box::new(ranked::Session::new(lobby, self.ranked.clone()))
        } else {
            Box::new(NoSessionRules)
        }
    }

    fn may_write(&self, name: &str, writer: &str, ussid: u32) -> bool {
        ranked::may_write(name, writer, ussid).unwrap_or(true)
    }

    fn sized_assignment(&self, _build: Option<&str>) -> bool {
        true
    }

    fn members_by_user(&self, _mode: &str) -> bool {
        true
    }

    fn room_properties(&self, _mode: &str) -> bool {
        true
    }

    fn call(&self, path: &str, user: &str, name: Option<&str>, body: &[u8], now: f64) -> Option<Result<Vec<u8>, (u32, String)>> {
        ranked::call(&self.ranked, path, user, name, body, now)
    }

    // Enable document tracing until Phase 7 live game traces reveal MTF's exact tenant, modes, capacity, and docs.
    fn traces_documents(&self, _mode: &str) -> bool {
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_are_consistent() {
        assert_eq!(PRODUCT.id, "mtfmp");
        assert_eq!(PRODUCT.ticket_prefix, "mtf1");
        assert_eq!(PRODUCT.env_prefix, "MTFMP");
        assert_eq!(PRODUCT.version, include_str!("../../../VERSION").trim());
        assert!(PRODUCT.game.len() <= 24 && PRODUCT.game.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit()));
        assert!(Rules::default().traces_documents("play"));
    }
}
