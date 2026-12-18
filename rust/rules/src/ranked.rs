// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! Ranked Match.

use lobby::leaderboard::{self as lb, Browse, Score, Season};
use lobby::value::{Fields, Value};
use std::collections::BTreeMap;
use std::sync::Arc;

use lobby::rules::{MatchGroup, Round, Search};
use lobby::value::Document;
use lobby::SessionRules;
use lobby::{code, wire};

use crate::store::{self, Profile, Ranked, Record, Store, SCOPES};

/// The game's own tables (1.1.1, `0x13f9004` and `0x13f9030` of its module), which it uses when a server has none: the
/// ratings ranks 1..11 start at, and the point of each of the 12 ranks (C-, C, C+, B-, ... S+).
pub const RANK_TABLE: [i64; 11] = [1200, 1466, 1733, 1933, 2066, 2200, 2333, 2466, 2600, 2733, 2933];
pub const RANK_POINTS: [i64; 12] = [0, 1, 2, 10, 11, 12, 20, 21, 22, 30, 31, 32];
/// A new player's rating (the game's default: rank B), and where the lowest rank's gauge starts.
pub const START: i64 = 2000;
pub const MIN_GAUGE: i64 = 933;

pub const CONFIG: &str = "networkRankMatchmakingConfig";

/// Who meets in a ranked match: the same mode (with or without Fever Rackets, singles or doubles) of the same version
/// of the game. The court is not asked for: it changes by the clock, and two clocks differ.
pub fn match_group(mode: &str, attributes: &Fields) -> Option<MatchGroup> {
    if mode != CONFIG {
        return None;
    }
    let number = |name: &str| attributes.get(name).and_then(Value::as_int);
    let players = number("MaxNum").filter(|n| (2..=4).contains(n)).unwrap_or(2) as usize;
    let key = ["GameMode", "BuildRevision", "OpenMatchRev"].map(|n| format!("{n}={:?}", attributes.get(n))).join(" ");
    Some(MatchGroup { key: format!("{key} players={players}"), players })
}

/// When a ranked search found nobody. The game then asks its player, or after "Search All Modes", which begins with one
/// of the four modes at random, goes on with the next by itself, and asks only after all four (live and in its code).
/// So of those who go through the modes the first stays in one until everyone who came later has been in all four: at one
/// pace they would miss each other for ever.
pub fn search_over(s: &Search) -> bool {
    match s.moves {
        Some(false) => s.waited >= SEARCH_SECS,
        // even with all who search now there is no match in this mode (doubles)
        Some(true) if s.others > 0 && s.others < s.missing => s.waited >= HOP_SECS,
        // together, and so they go on together
        _ if !s.alone => s.waited >= STAY_SECS,
        _ if s.others == 0 => s.waited >= SEARCH_SECS,
        None if s.others < s.missing => s.waited >= STAY_SECS,
        // newcomers start the wait again, up to a limit: the game signs out of a search silent for 150 s
        _ if !s.older => s.waited.min(s.settled) >= HOLD_SECS || s.waited >= LONGEST_SECS,
        Some(true) => s.waited >= HOP_SECS,
        None => s.waited >= STAY_SECS,
    }
}

pub fn call(store: &Store, path: &str, user: &str, ticket_name: Option<&str>, body: &[u8], now: f64) -> Option<Result<Vec<u8>, (u32, String)>> {
    if let Some(n) = ticket_name {
        store.note_name(user, n);
    }
    let name = wire::str_field(body, 1).ok().flatten().unwrap_or_default();
    match path {
        lb::FIND_CONFIG => {
            let id = wire::str_field(body, 2).ok().flatten().unwrap_or_default();
            if id != "rankTableApplicationConfig" {
                return None;
            }
            let list = |v: &[i64]| Value::List(v.iter().map(|n| Value::Int(*n)).collect());
            let values = Fields::new()
                .with("rankTable", list(&RANK_TABLE))
                .with("rankPointTable", list(&RANK_POINTS))
                .with("initRating", Value::Int(START))
                .with("minGaugeRating", Value::Int(MIN_GAUGE));
            Some(Ok(lb::application_config(&id, &values, 1_765_000_000, "1")))
        }
        // Asked for the first mode only, and taken for all four (live): the seasons of any mode.
        lb::GET_CATEGORY => {
            scope_of(&name)?;
            let current = store::season(now as u64);
            let oldest = store.oldest().unwrap_or(current).min(current);
            Some(Ok(lb::category(&name, current as u32, oldest as u32)))
        }
        lb::GET_SEASON => {
            let (category, asked) = name.split_once("/seasons/")?;
            let current = store::season(now as u64);
            let n = if asked == "current" { current } else { asked.parse().ok().filter(|n| (1..=current).contains(n))? };
            let season = Season { name: format!("{category}/seasons/{n}"), number: n as u32, start: store::season_start(n), end: store::season_start(n + 1) };
            Some(Ok(season.encode().into_bytes()))
        }
        lb::BROWSE => {
            let (season, browse) = lb::parse_browse(body)?;
            let (category, n) = season.split_once("/seasons/")?;
            let scope = scope_of(category)?;
            let all = store.ranking(n.parse().ok()?, scope);
            let mut scores = browsed(&all, &browse);
            for s in &mut scores {
                let month = all.iter().find(|r| r.user == s.holder).map(|r| r.month).unwrap_or_default();
                s.properties = properties(store.get(scope, &s.holder).total, month, store.look(&s.holder, scope));
                if let Some(country) = store.country(&s.holder) {
                    s.holder_properties.set("Country", Value::str(country));
                }
            }
            Some(Ok(lb::snapshot(&season, &scores, all.len(), now as u64)))
        }
        lb::GET_STORED => {
            let (_, rest) = name.split_once("/__grs_scopes/")?;
            let [scope, "__grs_users", player, "__grs_profiles", "default"] = rest.split('/').collect::<Vec<_>>()[..] else { return None };
            let fields = store.get(store::scope(scope)?, player).fields(store::season(now as u64));
            Some(Ok(lobby::value::Document::new(name.clone(), fields, now as u64).encode().into_bytes()))
        }
        // The game writes the profile it just read back. The profiles are the server's: acknowledged, not taken.
        lb::COMMIT_STORED => {
            let writes = wire::repeated_bytes(body, 2).ok()?;
            let one = wire::Msg::new().msg(1, &wire::seconds(now as u64));
            let out = writes.iter().fold(wire::Msg::new(), |m, _| m.msg(1, &one));
            Some(Ok(out.msg(2, &wire::seconds(now as u64)).into_bytes()))
        }
        lb::GET_HOLDER => Some(Ok(wire::Msg::new().bytes(1, &name).into_bytes())),
        // The value and the match counts are the server's own: only how the player looks is taken.
        lb::UPDATE_HOLDER => {
            let (holder, kept) = submitted(body, 4)?;
            if let Some(c) = kept.get("Country").and_then(Value::as_str).filter(|c| c.len() <= 8) {
                store.note_country(user, c);
            }
            Some(Ok(holder))
        }
        lb::REGISTER_SCORE => {
            let (score, kept) = submitted(body, 5)?;
            let told = String::from_utf8_lossy(body);
            let scope = told.split_once("tennisLeaderboard_").and_then(|(_, r)| SCOPES.get(r.get(..8)?.parse::<usize>().ok()?));
            let number = |k: &str| kept.get(k).and_then(Value::as_int);
            if let (Some(scope), Some(chara)) = (scope, number("Chara")) {
                store.note_look(user, scope, (chara, number("Costume").unwrap_or(0)));
            }
            Some(Ok(score))
        }
        lb::GET_SCORE => Some(Err((code::NOT_FOUND, "no score yet".into()))),
        _ => None,
    }
}

/// The ranked mode a leaderboard category (`.../tennisLeaderboard_<8 digits>`) is of.
fn scope_of(category: &str) -> Option<&'static str> {
    let (_, i) = category.rsplit_once("tennisLeaderboard_")?;
    SCOPES.get(i.parse::<usize>().ok()?).copied()
}

/// The message a `RegisterScore` or `UpdateHolder` hands in (field 1, or 2 after its parent's name) and its
/// properties (field `at` of it).
fn submitted(body: &[u8], at: u32) -> Option<(Vec<u8>, Fields)> {
    let one = [1, 2].into_iter().filter_map(|n| wire::bytes_field(body, n).ok().flatten()).find(|b| !b.starts_with(b"tenants/"))?;
    let kept = wire::bytes_field(one, at).ok().flatten().and_then(|b| Fields::decode(b).ok()).unwrap_or_default();
    Some((one.to_vec(), kept))
}

/// What the game shows beside a line's rating, by its own names for them.
fn properties(total: Record, month: Record, look: Option<(i64, i64)>) -> Fields {
    let mut out = Fields::new();
    for (span, r) in [("Total", total), ("Monthly", month)] {
        for (name, n) in [("Match", r.wins + r.losses), ("Win", r.wins), ("Lose", r.losses), ("Disconnect", r.disconnects)] {
            out.set(&format!("{name}{span}"), Value::Int(n));
        }
    }
    if let Some((chara, costume)) = look {
        out.set("Chara", Value::Int(chara));
        out.set("Costume", Value::Int(costume));
    }
    out
}

impl Profile {
    /// The stored document's fields, as the game reads and writes them.
    fn fields(&self, season: i64) -> Fields {
        let rating = Fields::new()
            .with("rating", Value::Double(self.rating))
            .with("deviation", Value::Double(self.deviation))
            .with("volatility", Value::Double(self.volatility));
        let mut stats = Fields::new();
        let month = if self.season == season { self.month } else { Record::default() };
        for (span, r) in [("total", self.total), ("monthly", month)] {
            for (name, n) in [("match", r.wins + r.losses), ("win", r.wins), ("lose", r.losses), ("disconnect", r.disconnects)] {
                stats.set(&format!("{name}_{span}"), Value::Int(n));
            }
        }
        Fields::new().with("rating", Value::Map(rating)).with("stats", Value::Map(stats))
    }

    /// This profile after one match against `other` (a team: its mean): Glicko-2, one match a period.
    fn after(&self, other: (f64, f64), won: bool) -> Self {
        const SCALE: f64 = 173.7178;
        const TAU: f64 = 0.5;
        let (phi, phi_o, sigma) = (self.deviation / SCALE, other.1 / SCALE, self.volatility);
        let g = 1.0 / (1.0 + 3.0 * phi_o * phi_o / std::f64::consts::PI.powi(2)).sqrt();
        let e = 1.0 / (1.0 + (-g * (self.rating - other.0) / SCALE).exp());
        let v = 1.0 / (g * g * e * (1.0 - e));
        let gain = g * (f64::from(u8::from(won)) - e);
        let delta = v * gain;
        let a = (sigma * sigma).ln();
        let f = |x: f64| {
            let (ex, d) = (x.exp(), phi * phi + v);
            ex * (delta * delta - d - ex) / (2.0 * (d + ex).powi(2)) - (x - a) / (TAU * TAU)
        };
        let mut low = a;
        let mut high = if delta * delta > phi * phi + v {
            (delta * delta - phi * phi - v).ln()
        } else {
            (1..100).map(|k| a - f64::from(k) * TAU).find(|x| f(*x) >= 0.0).unwrap_or(a - 100.0 * TAU)
        };
        let (mut fl, mut fh) = (f(low), f(high));
        for _ in 0..100 {
            if (high - low).abs() < 1e-6 {
                break;
            }
            let x = low + (low - high) * fl / (fh - fl);
            let fx = f(x);
            if fx * fh <= 0.0 {
                (low, fl) = (high, fh);
            } else {
                fl /= 2.0;
            }
            (high, fh) = (x, fx);
        }
        let volatility = (low / 2.0).exp();
        let phi = 1.0 / (1.0 / (phi * phi + volatility * volatility) + 1.0 / v).sqrt();
        Self { rating: self.rating + SCALE * phi * phi * gain, deviation: phi * SCALE, volatility, ..*self }
    }
}

const ROUNDS: &str = "docs/__rs/";
/// Seconds a round's verdict waits for the other players' reports after the first one.
pub const REPORT_WAIT_SECS: f64 = 30.0;

/// Seconds a singles player has to stay after the other one left, for the match to be won without a report: a game whose
/// opponent quits reports nothing (live). Two who go together lost their connection, and that is no result.
pub const QUIT_SECS: f64 = 15.0;

/// Whether `writer` may write `name`, when it is a round's document: only its own report. The round and the results
/// are the server's.
pub fn may_write(name: &str, writer: &str, ussid: u32) -> Option<bool> {
    let rest = name.strip_prefix(ROUNDS)?;
    let own = |id: &str| id == ussid.to_string() || lobby::users::same_user(id, writer);
    Some(matches!(rest.split('/').collect::<Vec<_>>()[..], [_, "reports", id] if own(id)))
}

/// Seconds of a ranked search that finds nobody ([`search_over`]): while nobody wants another mode, of the first one
/// there while somebody does, of a later one (or of some who wait for more), and of a later one in each mode after that.
/// The first one's is more than a later one needs for all four modes.
const SEARCH_SECS: f64 = 90.0;
const HOLD_SECS: f64 = 45.0;
const LONGEST_SECS: f64 = 130.0;
const STAY_SECS: f64 = 25.0;
const HOP_SECS: f64 = 3.0;

/// The most lines one answer has: as many as the game asks for at once (live).
const PAGE: usize = 300;

/// The lines of a ranking (the best first) a game asks for.
fn browsed(all: &[Ranked], browse: &Browse) -> Vec<Score> {
    let line = |(i, r): (usize, &Ranked)| Score {
        holder: r.user.clone(),
        display_name: r.name.clone(),
        value: r.score,
        rank: r.rank,
        place: i + 1,
        updated: r.updated,
        ..Default::default()
    };
    let page = |count: usize| if count == 0 { PAGE } else { count.min(PAGE) };
    let lines = all.iter().enumerate();
    match browse {
        Browse::Holders(ids) => lines.filter(|(_, r)| ids.contains(&r.user)).map(line).collect(),
        Browse::Range { start, count } => lines.skip(start - 1).take(page(*count)).map(line).collect(),
        Browse::Around { holder, count } => {
            let Some(at) = all.iter().position(|r| r.user == *holder) else { return Vec::new() };
            let count = page(*count);
            lines.skip(at.saturating_sub(count / 2).min(all.len().saturating_sub(count))).take(count).map(line).collect()
        }
    }
}

/// The teams of a round with their ranks, best first.
type Order = Vec<(i64, Vec<String>)>;

#[derive(Debug)]
struct Open {
    round: Round,
    scope: &'static str,
    /// The round's game record id: its results' document.
    id: String,
    members: Vec<(u32, String)>,
    reports: BTreeMap<String, Order>,
    /// Each player's `records`, as that player reported them (else as the first report of it): they go back in the result, where the game
    /// finds a player's new rating by the `UniqueId` in them.
    records: BTreeMap<String, Fields>,
    /// Who left before reporting, and when.
    gone: Vec<(String, f64)>,
    first_report: Option<f64>,
}

impl Open {
    fn left(&self, user: &str) -> bool {
        self.gone.iter().any(|(u, _)| u == user)
    }

    /// The order of a singles round nobody reported: who stayed beat who quit ([`QUIT_SECS`]).
    fn quit(&self) -> Option<Order> {
        let [(quitter, at), (stayed, later)] = &self.gone[..] else { return None };
        (self.round.users.len() == 2 && later - at >= QUIT_SECS).then(|| vec![(0, vec![stayed.clone()]), (1, vec![quitter.clone()])])
    }
}

/// The rounds of one ranked session.
#[derive(Debug)]
pub struct Session {
    lobby: String,
    store: Arc<Store>,
    open: Option<Open>,
}

impl Session {
    pub fn new(lobby: &str, store: Arc<Store>) -> Self {
        Self { lobby: lobby.to_owned(), store, open: None }
    }

    fn round_document(open: &Open, status: i64, cause: &str, now: f64) -> Document {
        let fields = Fields::new()
            .with("rcid", Value::str(&open.round.config))
            .with("uids", Value::List(open.round.users.iter().map(Value::str).collect()))
            .with("fields", Value::Map(open.round.fields.clone()))
            .with("status", Value::Int(status))
            .with("grid", Value::str(&open.id))
            .with("cause", Value::str(cause));
        Document::new(format!("{ROUNDS}{}", open.round.config), fields, now as u64)
    }

    /// The verdict, once every player reported, left, or had its time.
    fn judge(&mut self, now: f64) -> Vec<Document> {
        let Some(open) = &self.open else { return Vec::new() };
        let heard = |u: &String| open.reports.contains_key(u) || open.left(u);
        let late = open.first_report.is_some_and(|t| now - t >= REPORT_WAIT_SECS);
        if !open.round.users.iter().all(heard) && !late {
            return Vec::new();
        }
        let open = self.open.take().expect("open");
        let told: Vec<&Order> = open.reports.values().collect();
        let order: Option<Order> = match told[..] {
            [] => open.quit(),
            [first, ..] if told.iter().all(|o| *o == first) => Some(first.clone()),
            _ => None,
        };
        let Some(order) = order else {
            let cause = if told.is_empty() { "no reports" } else { "the reports disagree" };
            eprintln!("ranked: lobby {} round {}: no result ({cause})", self.lobby, open.id);
            return vec![Self::round_document(&open, 3, cause, now)];
        };
        let mean = |team: &[String]| {
            let all: Vec<Profile> = team.iter().map(|u| self.store.get(open.scope, u)).collect();
            let n = all.len().max(1) as f64;
            (all.iter().map(|p| p.rating).sum::<f64>() / n, (all.iter().map(|p| p.deviation.powi(2)).sum::<f64>() / n).sqrt())
        };
        let mut after: Vec<(String, Profile)> = Vec::new();
        if let [(a, one), (b, two)] = &order[..] {
            for (team, others, won) in [(one, two, a < b), (two, one, b < a)] {
                let other = mean(others);
                for u in team {
                    let old = self.store.get(open.scope, u);
                    let mut new = if a == b { old } else { old.after(other, won) };
                    let season = store::season(now as u64);
                    if new.season != season {
                        (new.season, new.month) = (season, Record::default());
                    }
                    for r in [&mut new.total, &mut new.month] {
                        r.wins += i64::from(won);
                        r.losses += i64::from(a != b && !won);
                        r.disconnects += i64::from(!won && open.left(u));
                    }
                    new.updated = now as u64;
                    eprintln!("ranked: {} {u}: {} {:.1} -> {:.1} (shown as {})", open.scope, if won { "won" } else { "lost" }, old.rating, new.rating, new.shown());
                    after.push((u.clone(), new));
                }
            }
        }
        for (u, p) in &after {
            self.store.set(open.scope, u, *p);
        }
        let users = after.iter().fold(Fields::new(), |f, (u, p)| {
            let rating = Fields::new().with("r", Value::Double(p.rating)).with("d", Value::Double(p.deviation)).with("v", Value::Double(p.volatility));
            f.with(u, Value::Map(Fields::new().with("rating", Value::Map(rating)).with("records", Value::Map(open.records.get(u).cloned().unwrap_or_default()))))
        });
        let teams = order.iter().map(|(rank, uids)| {
            Value::Map(Fields::new().with("rank", Value::Int(*rank)).with("uids", Value::List(uids.iter().map(Value::str).collect())))
        });
        // The game reads all of it from `gr`, as in a report; without that the result counts as empty.
        let result = Fields::new()
            .with("grid", Value::str(&open.id))
            .with("spu", Value::Bool(false))
            .with("teams", Value::List(teams.collect()))
            .with("users", Value::Map(users))
            .with("records", Value::Map(Fields::new()));
        vec![
            Document::new(format!("{ROUNDS}{}/results/{}", open.round.config, open.id), Fields::new().with("gr", Value::Map(result)), now as u64),
            Self::round_document(&open, 2, "", now),
        ]
    }
}

/// The teams a report names (`gr`: `{grid, spu, teams: [{rank, uids}]}`), the best first.
fn reported(fields: &Fields) -> Option<Order> {
    let Value::List(teams) = fields.get("gr")?.entries()?.get("teams")? else { return None };
    let team = |t: &Value| {
        let t = t.entries()?;
        let Value::List(uids) = t.get("uids")? else { return None };
        let mut uids: Vec<String> = uids.iter().filter_map(|u| u.as_str().map(str::to_owned)).collect();
        uids.sort();
        Some((t.get("rank")?.as_int()?, uids))
    };
    let mut order = teams.iter().map(team).collect::<Option<Order>>()?;
    order.sort();
    Some(order)
}

/// What a report says of the player `user` (`gr.users.<user>.records`).
fn records(fields: &Fields, user: &str) -> Option<Fields> {
    fields.get("gr")?.entries()?.get("users")?.entries()?.get(user)?.entries()?.get("records")?.entries().cloned()
}

impl SessionRules for Session {
    fn create_round(&mut self, round: &Round, members: &[(u32, String)], now: f64) -> Option<(String, Vec<Document>)> {
        if self.open.is_some() {
            return None; // one at a time: nobody starts over to lose a result
        }
        let scope = store::scope(&round.scope)?;
        let id = uuid::Uuid::new_v4().to_string();
        let open = Open { round: round.clone(), scope, id, members: members.to_vec(), reports: BTreeMap::new(), records: BTreeMap::new(), gone: Vec::new(), first_report: None };
        let doc = Self::round_document(&open, 1, "", now);
        self.open = Some(open);
        Some((format!("rounds/{}", round.config), vec![doc]))
    }

    fn on_write(&mut self, name: &str, fields: &Fields, _members: &[u32], now: f64) -> Vec<Document> {
        let Some((_, who)) = name.strip_prefix(ROUNDS).and_then(|r| r.split_once("/reports/")) else { return Vec::new() };
        let Some(open) = &mut self.open else { return Vec::new() };
        let Some(user) = open.members.iter().find(|(n, u)| n.to_string() == who || lobby::users::same_user(u, who)).map(|(_, u)| u.clone()) else {
            return Vec::new();
        };
        eprintln!("ranked: lobby {} report of {user}: {fields:?}", self.lobby);
        // Only a verdict about this round's players, each once, in two teams; and only a player's first one.
        let order = reported(fields).filter(|o| {
            let mut named: Vec<&String> = o.iter().flat_map(|(_, team)| team).collect();
            let mut players: Vec<&String> = open.round.users.iter().collect();
            named.sort();
            players.sort();
            o.len() == 2 && o.iter().all(|(_, team)| !team.is_empty()) && named == players
        });
        match order {
            Some(order) if open.round.users.contains(&user) => {
                if !open.reports.contains_key(&user) {
                    for u in &open.round.users {
                        let told = records(fields, u);
                        if let Some(told) = told.filter(|_| *u == user || !open.records.contains_key(u)) {
                            open.records.insert(u.clone(), told);
                        }
                    }
                    open.reports.insert(user, order);
                }
                open.first_report.get_or_insert(now);
            }
            _ => eprintln!("ranked: lobby {}: a report that is not about this round's players: ignored", self.lobby),
        }
        self.judge(now)
    }

    fn on_leave(&mut self, ussid: u32, now: f64) -> Vec<Document> {
        let Some(open) = &mut self.open else { return Vec::new() };
        if let Some((_, user)) = open.members.iter().find(|(n, _)| *n == ussid) {
            if !open.reports.contains_key(user) {
                open.gone.push((user.clone(), now));
            }
        }
        self.judge(now)
    }

    fn tick(&mut self, now: f64) -> Vec<Document> {
        self.judge(now)
    }

    fn in_event(&self) -> bool {
        self.open.is_some()
    }

    fn keeps(&self, name: &str) -> bool {
        name.starts_with(ROUNDS)
    }
}
