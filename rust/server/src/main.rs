// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! The MTFRecompMP server, `server` (`server.exe` on Windows): NobodyPlaysLonelyNow's server program (`npln/rust/server`, which
//! says what its commands are) as MTFRecompMP, with the game's rules and the players' rankings (`ranked.db` beside
//! the lobby's `server.toml`, or the file `MTFMP_RANKED_DB` names).

use npln_server::Game;
use seat::roster::Words;

/// What the seat server calls a match that is being played: the words MTFRecompMP's server has used since 0.1.0, which the
/// status pages that show it read.
const WORDS: Words = Words { playing: "racing", started_at: "raceStartedAt", ended_at: "raceEndedAt", map: "course" };

#[tokio::main]
async fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let rules = mtfmp_rules::Rules::new(mtfmp_rules::store::for_command(&args));
    let seats = seat::Options { words: WORDS, ..Default::default() };
    npln_server::run_game(mtfmp_rules::PRODUCT, Game::Npln(std::sync::Arc::new(rules)), seats).await
}

#[cfg(test)]
mod tests {
    use super::*;
    use seat::roster::{LobbyList, LobbyReport, Roster, Rules};

    /// The players' rankings are kept under these ids, and the mod works them out by itself (native/src/online.c).
    #[test]
    fn a_player_s_id_never_changes() {
        product::install(mtfmp_rules::PRODUCT);
        let start = |name| u64::from_str_radix(&lobby::users::ticket_user_id(name).replace('-', "")[..16], 16).unwrap() & (u64::MAX >> 1);
        assert_eq!((start("MarioTest"), start("ann")), (0x4737_c6df_9dde_54c6, 0x32fb_745d_a740_52c6));
    }

    /// A status page that was made for an earlier version reads the same words.
    #[test]
    fn a_match_is_told_in_the_words_of_earlier_versions() {
        product::install(mtfmp_rules::PRODUCT);
        let issuer = ticket::Issuer::new("t", ticket::Issuer::generate());
        let mut roster = Roster::new(Rules { words: WORDS, ..Rules::default() }, issuer);
        let ann = roster.join("Ann", 1_000).unwrap().view.session_id;
        let playing = LobbyReport {
            kind: "room-public".into(),
            state: "in_event".into(),
            capacity: 2,
            members: vec![(ann, 1)],
            names: vec![Some("Ann".into())],
            started_at: Some(1_500),
            ended_at: Some(1_200),
            ..Default::default()
        };
        roster.report_list(LobbyList { lobbies: vec![playing], ..Default::default() }, 2_000);
        let told = serde_json::to_value(roster.lobbies(2_000)).unwrap();
        let room = &told["lobbies"][0];
        assert_eq!(room["state"], "racing", "{told}");
        assert_eq!((&room["raceStartedAt"], &room["raceEndedAt"]), (&1_500.into(), &1_200.into()));
        let names: Vec<&str> = room.as_object().unwrap().keys().map(String::as_str).collect();
        assert!(names.contains(&"course") && !names.contains(&"map") && !names.contains(&"startedAt"), "{names:?}");
    }
}
