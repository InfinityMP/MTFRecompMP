// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! The MTFRecompMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which
//! says what its commands are) as MTFRecompMP, with the game's rules and the players' rankings (`ranked.db` beside
//! the lobby's `server.toml`, or the file `MTFMP_RANKED_DB` names).

#[tokio::main]
async fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let rules = mtfmp_rules::Rules::new(mtfmp_rules::store::for_command(&args));
    npln_server::run(mtfmp_rules::PRODUCT, std::sync::Arc::new(rules)).await
}
