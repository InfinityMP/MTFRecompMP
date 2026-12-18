// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! Ranked Match on the lobby engine, as two copies of the game (1.1.1) played it live on 2026-12-16.

use std::sync::Arc;

use lobby::testkit::*;
use lobby::value::{Fields, Value};
use lobby::wire::{self, Msg};
use lobby::{CoreConfig, Policy};
use mtfmp_rules::ranked::CONFIG;
use mtfmp_rules::{Rules, PRODUCT};

const LB: &str = "/nn.npln.leaderboard.v1.LeaderboardService/";
const ROUND: &str = "/nn.npln.gamesync.v1.Gamesync/CreateRound";
const STORED: &str = "/nn.npln.ugcstore.v1.Ugcstore/GetDocument";
const RS: &str = "docs/__rs/networkRankConfigs";

fn world() -> World {
    product::install(PRODUCT);
    World::with_rules(CoreConfig::default(), Policy::default(), Arc::new(Rules::default()))
}

fn look(w: &World, p: &mut Player, game_mode: i64, players: i64) {
    let attributes = Fields::new()
        .with("Court", Value::Int(11))
        .with("BuildRevision", Value::Int(40021))
        .with("GameMode", Value::Int(game_mode))
        .with("OpenMatchRev", Value::Int(64))
        .with("MaxNum", Value::Int(players));
    let player = Msg::new().bytes(1, "tenants/current/users/current").msg(2, &attributes.encode());
    search_with(w, p, CONFIG, &player).unwrap();
}

/// Two players in a singles match.
fn pair(w: &World) -> (Player, Player) {
    let (mut a, mut b) = (sign_in(w, &dev_ticket("Ann")), sign_in(w, &dev_ticket("Bob")));
    look(w, &mut a, 2, 2);
    look(w, &mut b, 2, 2);
    assert!(assignment(&mut a).is_some() && assignment(&mut b).is_some());
    join_session(w, &mut a);
    join_session(w, &mut b);
    (a, b)
}

fn start(w: &World, host: &Player, players: &[&str], scope: &str) -> Result<Vec<u8>, u32> {
    let round = Msg::new().bytes(2, "roundConfigs/networkRankConfigs").bytes(3, format!("tenants/current/gameRecordScopes/{scope}"));
    let round = players.iter().fold(round, |m, u| m.bytes(4, format!("tenants/current/users/{u}")));
    w.unary(host.gs_conn, ROUND, Some(&host.token), &Msg::new().msg(1, &round.msg(5, &Msg::new())).into_bytes())
}

fn report(w: &World, who: &Player, best: &str, last: &str) {
    let team = |rank, uid: &str| {
        Value::Map(Fields::new().with("uids", Value::List(vec![Value::str(uid)])).with("rank", Value::Int(rank)))
    };
    let gr = Fields::new().with("spu", Value::Bool(false)).with("teams", Value::List(vec![team(0, best), team(1, last)])).with("grid", Value::str(""));
    let record = |n| Value::Map(Fields::new().with("records", Value::Map(Fields::new().with("UniqueId", Value::Int(n)))));
    let gr = gr.with("users", Value::Map(Fields::new().with(best, record(1)).with(last, record(0))));
    write(w, who, &format!("{RS}/reports/{}", who.uid), Fields::new().with("kind", Value::Int(2)).with("gr", Value::Map(gr)), None);
}

fn status(w: &World, p: &Player) -> i64 {
    get(w, p, RS).unwrap().get("status").unwrap().as_int().unwrap()
}

/// (rating, won, lost, disconnected) of the profile the game reads.
fn profile(w: &World, p: &Player, scope: &str) -> (f64, i64, i64, i64) {
    let name = format!("tenants/current/documents/__grs_scopes/{scope}/__grs_users/{}/__grs_profiles/default", p.uid);
    let doc = w.unary(p.conn, STORED, Some(&p.token), &Msg::new().bytes(1, name).0).unwrap();
    let fields = Fields::decode(wire::bytes_field(&doc, 2).unwrap().unwrap()).unwrap();
    let map = |k| fields.get(k).unwrap().entries().unwrap().clone();
    let Some(Value::Double(rating)) = map("rating").get("rating").cloned() else { panic!() };
    let n = |k| map("stats").get(k).unwrap().as_int().unwrap();
    assert_eq!(n("match_total"), n("win_total") + n("lose_total"));
    (rating, n("win_total"), n("lose_total"), n("disconnect_total"))
}

/// (rank, holder's name, rating) of the lines a browse answers; `part`: the request's oneof.
fn browse(w: &World, p: &Player, category: usize, part: (u32, Msg)) -> Vec<(u64, String, u64)> {
    let season = w.unary(p.conn, &format!("{LB}GetSeason"), Some(&p.token),
        &Msg::new().bytes(1, format!("tenants/current/categories/tennisLeaderboard_{category:08}/seasons/current")).0).unwrap();
    let season = wire::str_field(&season, 1).unwrap().unwrap();
    let reply = w.unary(p.conn, &format!("{LB}BrowseLeaderboard"), Some(&p.token), &Msg::new().bytes(1, &season).msg(part.0, &part.1).0).unwrap();
    let list = wire::bytes_field(&reply, 1).unwrap().unwrap();
    assert_eq!(wire::str_field(list, 1).unwrap().as_ref(), Some(&season), "the game aborts on another name here");
    wire::repeated_bytes(list, 2).unwrap().into_iter().map(|s| {
        assert!(wire::str_field(s, 1).unwrap().unwrap().starts_with(&format!("{season}/scoreHolders/")));
        let player = wire::bytes_field(s, 7).unwrap().unwrap();
        let account = wire::str_field(player, 5).unwrap().unwrap();
        assert!(account.starts_with("tenants/current/users/"), "the game finds its own line by it: {account}");
        let kept = Fields::decode(wire::bytes_field(s, 5).unwrap().unwrap()).unwrap();
        assert_eq!(kept.get("MatchMonthly"), Some(&Value::Int(1)));
        let holder = wire::bytes_field(s, 7).unwrap().unwrap();
        let rank = wire::bytes_field(s, 8).unwrap().unwrap();
        (wire::varint_field(rank, 1).unwrap().unwrap(), wire::str_field(holder, 3).unwrap().unwrap(), wire::varint_field(s, 3).unwrap().unwrap())
    }).collect()
}

const SCOPE: &str = "rankSinglesSPScopes";

#[test]
fn a_match_is_reported_judged_and_ranked() {
    let w = world();
    let (a, b) = pair(&w);
    assert_eq!(profile(&w, &a, SCOPE), (1500.0, 0, 0, 0));
    assert!(browse(&w, &a, 2, (5, Msg::new())).is_empty());
    let round = start(&w, &a, &[&b.uid, &a.uid], SCOPE).unwrap();
    assert_eq!(wire::str_field(&round, 1).unwrap().as_deref(), Some("rounds/networkRankConfigs"));
    assert_eq!(status(&w, &b), 1);
    report(&w, &b, &b.uid, &a.uid);
    assert_eq!(status(&w, &b), 1, "waits for the other report");
    report(&w, &a, &b.uid, &a.uid);
    assert_eq!(status(&w, &b), 2);
    let id = get(&w, &a, RS).unwrap().get("grid").unwrap().as_str().unwrap().to_owned();
    let result = get(&w, &a, &format!("{RS}/results/{id}")).unwrap().get("gr").unwrap().entries().unwrap().clone();
    for (p, n) in [(&a, 0), (&b, 1)] {
        let user = result.get("users").unwrap().entries().unwrap().get(&p.uid).unwrap().entries().unwrap().clone();
        let Some(Value::Double(new)) = user.get("rating").unwrap().entries().unwrap().get("r").cloned() else { panic!() };
        assert_eq!(new, profile(&w, p, SCOPE).0);
        assert_eq!(user.get("records").unwrap().entries().unwrap().get("UniqueId"), Some(&Value::Int(n)), "the game finds the player by it");
    }

    let (won, lost) = (profile(&w, &b, SCOPE), profile(&w, &a, SCOPE));
    assert!((won.0 - 1662.3).abs() < 0.1 && (lost.0 - 1337.7).abs() < 0.1, "{won:?} {lost:?}");
    assert_eq!((won.1, won.2, lost.1, lost.2), (1, 0, 0, 1));
    assert_eq!(profile(&w, &a, "rankSinglesScopes").0, 1500.0, "each mode has its own rating");

    let all = [(1, "Bob".to_owned(), 2219), (2, "Ann".to_owned(), 1784)];
    assert_eq!(browse(&w, &a, 2, (5, Msg::new().varint(1, 1).varint(2, 10))), all);
    assert_eq!(browse(&w, &a, 2, (4, Msg::new().bytes(1, format!("tenants/current/holders/{}", a.uid)).varint(2, 10))), all);
    assert_eq!(browse(&w, &a, 2, (3, Msg::new().bytes(1, format!("tenants/current/holders/{}", a.uid)))), all[1..]);
    assert!(browse(&w, &a, 0, (5, Msg::new())).is_empty());

    let name = "tenants/current/categories/tennisLeaderboard_00000002";
    let category = w.unary(a.conn, &format!("{LB}GetCategory"), Some(&a.token), &Msg::new().bytes(1, name).0).unwrap();
    assert_eq!(wire::str_field(&category, 1).unwrap().as_deref(), Some(name));
    let (current, oldest) = (wire::varint_field(&category, 2).unwrap().unwrap(), wire::varint_field(&category, 3).unwrap().unwrap());
    assert!(oldest == current && current > 0, "{oldest} {current}");
}

#[test]
fn modes_do_not_mix_and_doubles_waits_for_four() {
    let w = world();
    let mut p: Vec<Player> = ["A", "B", "C", "D", "E"].iter().map(|n| sign_in(&w, &dev_ticket(n))).collect();
    look(&w, &mut p[0], 2, 2);
    for q in &mut p[1..4] {
        look(&w, q, 3, 4);
    }
    w.advance(20.0);
    assert!(p.iter_mut().take(4).all(|q| assignment(q).is_none()));
    look(&w, &mut p[4], 3, 4);
    assert!(p[1..].iter_mut().all(|q| assignment(q).unwrap().1.len() == 4));
    assert!(assignment(&mut p[0]).is_none());
}

/// The last state of a search that ended (4 = timed out), if it did.
fn ended(p: &mut Player) -> Option<u64> {
    let out = drain(p.track.as_mut()?);
    let last = out.iter().find_map(|o| if let lobby::Out::Message(m) = o { wire::varint_field(m, 5).unwrap() } else { None });
    last.inspect(|_| assert!(out.contains(&lobby::Out::ok())))
}

/// (GameMode, MaxNum) of the step `n` of "Search All Modes" as the game goes through them from the mode `from` (0..4):
/// every step changes the rackets, every second one between singles and doubles.
fn step(from: usize, n: usize) -> (i64, i64) {
    let (doubles, plain) = ((from / 2 + n / 2) % 2, (from + n) % 2);
    ([[2, 4], [3, 5]][doubles][plain], 2 + 2 * doubles as i64)
}

/// "Search All Modes" in two copies, whatever mode each begins with and however far apart. After all four modes the game
/// asks its player, who says yes here: it begins with any mode again.
#[test]
fn two_who_search_all_modes_meet() {
    let (mut slowest, mut asked, mut total) = (0, 0, 0);
    for (first, later) in (0..16).flat_map(|f| [0, 1, 2, 10, 24, 40, 80, 100, 130].map(|l| (f, l))) {
        let w = world();
        let mut p = [sign_in(&w, &dev_ticket("Ann")), sign_in(&w, &dev_ticket("Bob"))];
        let mut from = [first / 4, first % 4];
        let mut next = [Some((0, 0)), Some((later, 0))]; // (when, step) of the next search
        let mut step_of = [0, 0];
        let met = (0..600).find(|t| {
            for i in 0..2 {
                match if next[i].is_none() { ended(&mut p[i]) } else { None } {
                    Some(4) if step_of[i] == 3 => {
                        asked += u32::from(i == 1);
                        from[i] = (from[i] + 3) % 4;
                        next[i] = Some((t + 10, 0));
                    }
                    Some(4) => next[i] = Some((t + 2, step_of[i] + 1)),
                    Some(3) => return true,
                    other => assert_eq!(other, None),
                }
                if let Some((_, n)) = next[i].filter(|(when, _)| when <= t) {
                    (next[i], step_of[i]) = (None, n);
                    let (mode, players) = step(from[i], n);
                    look(&w, &mut p[i], mode, players);
                }
            }
            w.advance(1.0);
            false
        });
        let met = met.unwrap_or_else(|| panic!("{first} {later}: never met")) - later;
        (slowest, total) = (slowest.max(met), total + 1);
    }
    println!("slowest {slowest} s; the later one was asked in {asked} of {total}");
    assert!(slowest <= 150 && asked * 4 <= total, "{slowest} s, asked {asked} of {total}");
}

/// One who wants a single mode, and says so again when asked, is not asked sooner because others want another mode.
#[test]
fn a_search_of_one_mode_goes_on_when_its_player_says_so() {
    let w = world();
    let (mut a, mut b) = (sign_in(&w, &dev_ticket("Ann")), sign_in(&w, &dev_ticket("Bob")));
    let wait = |secs: i32| (0..secs).for_each(|_| w.advance(1.0));
    look(&w, &mut a, 2, 2);
    wait(85);
    assert_eq!(ended(&mut a), None);
    wait(10);
    assert_eq!(ended(&mut a), Some(4));
    look(&w, &mut b, 3, 4);
    look(&w, &mut a, 2, 2);
    wait(85);
    assert_eq!((ended(&mut a), ended(&mut b)), (None, Some(4)));
    look(&w, &mut b, 2, 2);
    assert_eq!(ended(&mut a), Some(3));
}

#[test]
fn who_quits_loses() {
    let w = world();
    let (a, b) = pair(&w);
    start(&w, &a, &[&a.uid, &b.uid], SCOPE).unwrap();
    w.core.connection_closed(a.gs_conn);
    w.advance(6.0);
    report(&w, &b, &b.uid, &a.uid);
    assert_eq!(status(&w, &b), 2);
    assert_eq!(profile(&w, &b, SCOPE).1, 1);
    let quitter = profile(&w, &a, SCOPE);
    assert!(quitter.0 < 1500.0);
    assert_eq!((quitter.2, quitter.3), (1, 1));
}

/// The game of who stays reports nothing (live, 2026-12-16).
#[test]
fn who_stays_wins_without_a_report() {
    for (apart, wins) in [(100, 1), (3, 0)] {
        let w = world();
        let (a, b) = pair(&w);
        start(&w, &a, &[&a.uid, &b.uid], SCOPE).unwrap();
        w.core.connection_closed(a.gs_conn);
        for _ in 0..apart {
            w.advance(1.0);
        }
        w.core.connection_closed(b.gs_conn);
        w.advance(10.0);
        let (quitter, stayed) = (profile(&w, &a, SCOPE), profile(&w, &b, SCOPE));
        assert_eq!((stayed.1, stayed.2, stayed.3, quitter.1, quitter.2, quitter.3), (wins, 0, 0, 0, wins, wins), "{apart} s apart");
    }
}

#[test]
fn two_stories_are_no_result() {
    let w = world();
    let (a, b) = pair(&w);
    start(&w, &a, &[&a.uid, &b.uid], SCOPE).unwrap();
    report(&w, &a, &a.uid, &b.uid);
    report(&w, &b, &b.uid, &a.uid);
    assert_eq!(status(&w, &b), 3);
    assert_eq!((profile(&w, &a, SCOPE).0, profile(&w, &b, SCOPE).0), (1500.0, 1500.0));
}

#[test]
fn nobody_decides_for_others() {
    let w = world();
    let (a, b) = pair(&w);
    let c = sign_in(&w, &dev_ticket("Cid"));
    assert!(start(&w, &a, &[&a.uid, &c.uid], SCOPE).is_err(), "not in the session");
    start(&w, &a, &[&a.uid, &b.uid], SCOPE).unwrap();
    assert!(start(&w, &a, &[&a.uid, &b.uid], SCOPE).is_err(), "one round at a time");
    // another's report, the round and a result
    let gr = Fields::new().with("kind", Value::Int(2));
    for name in [format!("{RS}/reports/{}", b.uid), RS.to_owned(), format!("{RS}/results/x")] {
        let _ = try_write(&w, &a, &name, gr.clone());
        assert_ne!(get(&w, &a, &name), Some(gr.clone()), "{name}");
    }
    report(&w, &a, &a.uid, &c.uid); // about someone else
    w.advance(60.0);
    assert_eq!(status(&w, &a), 1);
    // the game writes its profile back: the server's stays
    let doc = Msg::new().bytes(1, format!("tenants/current/documents/__grs_scopes/{SCOPE}/__grs_users/{}/__grs_profiles/default", a.uid))
        .msg(2, &Fields::new().with("rating", Value::Map(Fields::new().with("rating", Value::Double(9999.0)))).encode());
    let body = Msg::new().bytes(1, "tenants/current").msg(2, &Msg::new().msg(1, &Msg::new().msg(1, &doc)));
    w.unary(a.conn, "/nn.npln.ugcstore.v1.Ugcstore/CommitDocuments", Some(&a.token), &body.0).unwrap();
    assert_eq!(profile(&w, &a, SCOPE).0, 1500.0);
}
