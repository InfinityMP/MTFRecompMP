// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
// Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
//! Every player's ranked profile, kept in a SQLite file of this game's own (`ranked.db`, next to the lobby's
//! `server.toml`).
//!
//! The rows live in memory: a read never waits for the disk. A change goes to the file on a thread of its own.
//! A season is a calendar month (UTC), numbered as the game numbers them: months since January 2000.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, Sender};
use std::sync::Mutex;
use std::thread::JoinHandle;

use rusqlite::{params, Connection};

/// The four ranked modes as the game names their records, in the order of its leaderboards (`tennisLeaderboard_0000000<n>`).
pub const SCOPES: [&str; 4] = ["rankSinglesScopes", "rankDoublesScopes", "rankSinglesSPScopes", "rankDoublesSPScopes"];
/// A new player's Glicko-2 rating: the game shows it as 2000 (rank B), see [`Profile::shown`].
pub const START: f64 = 1500.0;

/// Wins, losses and matches quit.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Record {
    pub wins: i64,
    pub losses: i64,
    pub disconnects: i64,
}

/// A player's rating in one scope (Glicko-2's three numbers, on Glicko's scale) and its record.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Profile {
    pub rating: f64,
    pub deviation: f64,
    pub volatility: f64,
    pub total: Record,
    /// The season `month` is of.
    pub season: i64,
    pub month: Record,
    pub updated: u64,
}

impl Default for Profile {
    fn default() -> Self {
        Self { rating: START, deviation: 350.0, volatility: 0.06, total: Record::default(), season: 0, month: Record::default(), updated: 0 }
    }
}

impl Profile {
    /// The rating the game shows and ranks by, as the game itself works it out of a match result (1.1.1, `0x1023660` of
    /// its module; live, four of four): 4/3 of Glicko's, and the month's wins and quits on top.
    pub fn shown(&self) -> i64 {
        let bonus = (3 * self.month.wins - 30 * self.month.disconnects).clamp(-300, 999);
        ((self.rating as f32 * (4.0 / 3.0)).round() as i64 + bonus).clamp(0, 9999)
    }
}

/// One line of a season's ranking.
#[derive(Clone, Debug, PartialEq)]
pub struct Ranked {
    /// 1 = the best; equal scores share a rank.
    pub rank: usize,
    pub user: String,
    pub name: String,
    /// [`Profile::shown`] after its last match of the season.
    pub score: i64,
    /// Its record of that season.
    pub month: Record,
    pub updated: u64,
}

/// The season of `now` (seconds since 1970): months since January 2000.
pub fn season(now: u64) -> i64 {
    let (y, m) = month_of(now as i64 / 86_400);
    (y - 2000) * 12 + m - 1
}

/// When a season starts (seconds since 1970).
pub fn season_start(season: i64) -> u64 {
    (days(2000 + season.div_euclid(12), season.rem_euclid(12) + 1) * 86_400).max(0) as u64
}

/// Days from 1970-01-01 to the first of a month.
fn days(year: i64, month: i64) -> i64 {
    let y = if month <= 2 { year - 1 } else { year };
    let of_year = (153 * ((month + 9) % 12) + 2) / 5;
    let (era, yoe) = (y.div_euclid(400), y.rem_euclid(400));
    era * 146_097 + yoe * 365 + yoe / 4 - yoe / 100 + of_year - 719_468
}

fn month_of(day: i64) -> (i64, i64) {
    let mut year = 1970 + day.div_euclid(366);
    while days(year + 1, 1) <= day {
        year += 1;
    }
    (year, (1..=12).rev().find(|m| days(year, *m) <= day).unwrap_or(1))
}

/// The ranked file of `server <args>` (`args` without the program): `<PREFIX>_RANKED_DB` when set, else `ranked.db`
/// beside the `server.toml` its lobby reads: `server lobby [config]`'s, or the data folder's (`--data`,
/// `<PREFIX>_DATA`, else `<id>-data` beside the program) for `server host` and no arguments. None: a command without a
/// lobby.
pub fn file_for(args: &[String], env: impl Fn(&str) -> Option<String>, program_dir: Option<&Path>) -> Option<PathBuf> {
    let p = crate::PRODUCT;
    let var = |k: &str| env(&p.env(k)).filter(|v| !v.trim().is_empty());
    let cmd = args.first().map(String::as_str);
    if !matches!(cmd, None | Some("host") | Some("lobby")) {
        return None;
    }
    if let Some(file) = var("RANKED_DB") {
        return Some(PathBuf::from(file));
    }
    if cmd == Some("lobby") {
        let config = Path::new(args.get(1).map_or("config/server.toml", String::as_str));
        return Some(config.parent().unwrap_or(Path::new("")).join("ranked.db"));
    }
    let flag = args.iter().position(|a| a == "--data").and_then(|i| args.get(i + 1)).cloned();
    let data = flag.or_else(|| var("DATA")).map(PathBuf::from).or_else(|| program_dir.map(|d| d.join(format!("{}-data", p.id))))?;
    Some(data.join("ranked.db"))
}

/// The profiles of `server <args>`: its file ([`file_for`]), or memory only for a command without a lobby or when the
/// file cannot be opened (said on stderr).
pub fn for_command(args: &[String]) -> Store {
    let program_dir = std::env::current_exe().ok().and_then(|e| e.parent().map(Path::to_owned));
    let Some(file) = file_for(args, |k| std::env::var(k).ok(), program_dir.as_deref()) else { return Store::default() };
    if let Some(dir) = file.parent().filter(|d| !d.as_os_str().is_empty()) {
        let _ = std::fs::create_dir_all(dir);
    }
    match Store::open(&file) {
        Ok(s) => {
            eprintln!("{} lobby: {} ranked profile(s) in {}", crate::PRODUCT.id, s.rows.lock().unwrap().profiles.len(), file.display());
            s
        }
        Err(e) => {
            // under systemd (JOURNAL_STREAM) "<3>" makes the line an error in the journal, so a check can find it
            let level = if std::env::var_os("JOURNAL_STREAM").is_some() { "<3>" } else { "" };
            eprintln!("{level}ERROR ranked store: memory only: {} cannot be opened ({e}); every ranking is lost when the server stops", file.display());
            Store::default()
        }
    }
}

const SCHEMA: &str = "
CREATE TABLE IF NOT EXISTS profile (
    user              TEXT    NOT NULL,  -- the player's user id
    scope             TEXT    NOT NULL,  -- the game's name of the ranked mode
    rating            REAL    NOT NULL,
    deviation         REAL    NOT NULL,
    volatility        REAL    NOT NULL,
    wins              INTEGER NOT NULL,
    losses            INTEGER NOT NULL,
    disconnects       INTEGER NOT NULL,
    season            INTEGER NOT NULL,  -- the season (months since January 2000) of the next three
    month_wins        INTEGER NOT NULL,
    month_losses      INTEGER NOT NULL,
    month_disconnects INTEGER NOT NULL,
    updated           INTEGER NOT NULL,  -- seconds since 1970
    PRIMARY KEY (user, scope)
);
CREATE TABLE IF NOT EXISTS score (       -- the score a player last had in each season it played
    season  INTEGER NOT NULL,
    scope   TEXT    NOT NULL,
    user    TEXT    NOT NULL,
    score   INTEGER NOT NULL,            -- as the game shows it
    wins        INTEGER NOT NULL,        -- of that season, like the next two
    losses      INTEGER NOT NULL,
    disconnects INTEGER NOT NULL,
    updated INTEGER NOT NULL,
    PRIMARY KEY (season, scope, user)
);
CREATE TABLE IF NOT EXISTS player (
    user TEXT PRIMARY KEY,
    name TEXT NOT NULL                   -- the name of its last seat ticket
);
CREATE TABLE IF NOT EXISTS country (
    user    TEXT PRIMARY KEY,
    country TEXT NOT NULL                -- as the game names it
);
CREATE TABLE IF NOT EXISTS look (        -- who a player last played a ranked match as
    user    TEXT    NOT NULL,
    scope   TEXT    NOT NULL,
    chara   INTEGER NOT NULL,            -- the game's numbers
    costume INTEGER NOT NULL,
    PRIMARY KEY (user, scope)
);";

type Scope = &'static str;

enum Job {
    Profile(String, Scope, Profile),
    Name(String, String),
    Country(String, String),
    Look(String, Scope, (i64, i64)),
    /// Answered once every change sent before it is on disk.
    Flush(Sender<()>),
}

#[derive(Default)]
struct Rows {
    profiles: HashMap<(String, Scope), Profile>,
    /// (season, scope) -> user -> (score, the season's record, updated).
    scores: HashMap<(i64, Scope), HashMap<String, (i64, Record, u64)>>,
    names: HashMap<String, String>,
    countries: HashMap<String, String>,
    looks: HashMap<(String, Scope), (i64, i64)>,
}

/// Everyone's profiles. The default one is kept only while the server runs.
#[derive(Default)]
pub struct Store {
    rows: Mutex<Rows>,
    writer: Mutex<Option<(Sender<Job>, JoinHandle<()>)>>,
}

impl std::fmt::Debug for Store {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Store").finish_non_exhaustive()
    }
}

/// The scope of this name.
pub fn scope(name: &str) -> Option<Scope> {
    SCOPES.iter().copied().find(|s| *s == name)
}

impl Store {
    /// The profiles in the file `path` (made when missing), loaded whole.
    pub fn open(path: &Path) -> Result<Self, Box<dyn std::error::Error>> {
        let db = Connection::open(path)?;
        db.pragma_update(None, "journal_mode", "WAL")?;
        db.pragma_update(None, "synchronous", "NORMAL")?;
        db.execute_batch(SCHEMA)?;
        let mut rows = Rows::default();
        {
            let mut q = db.prepare(
                "SELECT user, scope, rating, deviation, volatility, wins, losses, disconnects, season, month_wins, month_losses,
                        month_disconnects, updated FROM profile",
            )?;
            let it = q.query_map([], |r| {
                let record = |at: usize| Ok::<_, rusqlite::Error>(Record { wins: r.get(at)?, losses: r.get(at + 1)?, disconnects: r.get(at + 2)? });
                let p = Profile {
                    rating: r.get(2)?,
                    deviation: r.get(3)?,
                    volatility: r.get(4)?,
                    total: record(5)?,
                    season: r.get(8)?,
                    month: record(9)?,
                    updated: r.get::<_, i64>(12)?.max(0) as u64,
                };
                Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?, p))
            })?;
            for row in it {
                let (user, name, p) = row?;
                if let Some(s) = scope(&name) {
                    rows.profiles.insert((user, s), p);
                }
            }
            let mut q = db.prepare("SELECT season, scope, user, score, updated, wins, losses, disconnects FROM score")?;
            let it = q.query_map([], |r| {
                let month = Record { wins: r.get(5)?, losses: r.get(6)?, disconnects: r.get(7)? };
                Ok((r.get::<_, i64>(0)?, r.get::<_, String>(1)?, r.get::<_, String>(2)?, r.get::<_, i64>(3)?, r.get::<_, i64>(4)?, month))
            })?;
            for row in it {
                let (season, name, user, score, updated, month) = row?;
                if let Some(s) = scope(&name) {
                    rows.scores.entry((season, s)).or_default().insert(user, (score, month, updated.max(0) as u64));
                }
            }
            let mut q = db.prepare("SELECT user, name FROM player")?;
            for row in q.query_map([], |r| Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?)))? {
                let (user, name) = row?;
                rows.names.insert(user, name);
            }
            let mut q = db.prepare("SELECT user, country FROM country")?;
            for row in q.query_map([], |r| Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?)))? {
                let (user, country) = row?;
                rows.countries.insert(user, country);
            }
            let mut q = db.prepare("SELECT user, scope, chara, costume FROM look")?;
            for row in q.query_map([], |r| Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?, (r.get(2)?, r.get(3)?))))? {
                let (user, name, look) = row?;
                if let Some(s) = scope(&name) {
                    rows.looks.insert((user, s), look);
                }
            }
        }
        let (tx, rx) = mpsc::channel();
        let handle = std::thread::Builder::new().name("ranked-writer".into()).spawn(move || write_loop(db, rx))?;
        Ok(Self { rows: Mutex::new(rows), writer: Mutex::new(Some((tx, handle))) })
    }

    fn send(&self, job: Job) -> bool {
        self.writer.lock().unwrap().as_ref().is_some_and(|(tx, _)| tx.send(job).is_ok())
    }

    /// `user`'s profile in `scope` (a new player's when it has none).
    pub fn get(&self, scope: Scope, user: &str) -> Profile {
        self.rows.lock().unwrap().profiles.get(&(user.to_owned(), scope)).copied().unwrap_or_default()
    }

    /// Keep `user`'s new profile, and what the game shows of it as its score of the profile's season.
    pub fn set(&self, scope: Scope, user: &str, p: Profile) {
        {
            let mut rows = self.rows.lock().unwrap();
            rows.profiles.insert((user.to_owned(), scope), p);
            rows.scores.entry((p.season, scope)).or_default().insert(user.to_owned(), (p.shown(), p.month, p.updated));
        }
        self.send(Job::Profile(user.to_owned(), scope, p));
    }

    /// `user` signed in as `name`.
    pub fn note_name(&self, user: &str, name: &str) {
        let mut rows = self.rows.lock().unwrap();
        if rows.names.get(user).map(String::as_str) != Some(name) {
            rows.names.insert(user.to_owned(), name.to_owned());
            drop(rows);
            self.send(Job::Name(user.to_owned(), name.to_owned()));
        }
    }

    pub fn country(&self, user: &str) -> Option<String> {
        self.rows.lock().unwrap().countries.get(user).cloned()
    }

    pub fn note_country(&self, user: &str, country: &str) {
        self.rows.lock().unwrap().countries.insert(user.to_owned(), country.to_owned());
        self.send(Job::Country(user.to_owned(), country.to_owned()));
    }

    /// The character and costume `user` last had in `scope`.
    pub fn look(&self, user: &str, scope: Scope) -> Option<(i64, i64)> {
        self.rows.lock().unwrap().looks.get(&(user.to_owned(), scope)).copied()
    }

    pub fn note_look(&self, user: &str, scope: Scope, look: (i64, i64)) {
        self.rows.lock().unwrap().looks.insert((user.to_owned(), scope), look);
        self.send(Job::Look(user.to_owned(), scope, look));
    }

    /// The first season anyone played in, in any mode.
    pub fn oldest(&self) -> Option<i64> {
        self.rows.lock().unwrap().scores.keys().map(|(n, _)| *n).min()
    }

    /// A season's ranking, the best first: everyone who played in it.
    pub fn ranking(&self, season: i64, scope: Scope) -> Vec<Ranked> {
        let rows = self.rows.lock().unwrap();
        let Some(scores) = rows.scores.get(&(season, scope)) else { return Vec::new() };
        let mut out: Vec<Ranked> = scores
            .iter()
            .map(|(user, (score, month, updated))| Ranked {
                rank: 0,
                name: rows.names.get(user).cloned().unwrap_or_default(),
                user: user.clone(),
                score: *score,
                month: *month,
                updated: *updated,
            })
            .collect();
        out.sort_by(|a, b| b.score.cmp(&a.score).then(a.updated.cmp(&b.updated)).then(a.user.cmp(&b.user)));
        for i in 0..out.len() {
            out[i].rank = if i > 0 && out[i].score == out[i - 1].score { out[i - 1].rank } else { i + 1 };
        }
        out
    }

    /// Wait until every change so far is in the file.
    pub fn flush(&self) {
        let (done, wait) = mpsc::channel();
        if self.send(Job::Flush(done)) {
            let _ = wait.recv();
        }
    }
}

impl Drop for Store {
    fn drop(&mut self) {
        if let Some((tx, handle)) = self.writer.get_mut().unwrap().take() {
            drop(tx);
            let _ = handle.join();
        }
    }
}

fn save(db: &mut Connection, jobs: &[Job]) -> rusqlite::Result<()> {
    let tx = db.transaction()?;
    for job in jobs {
        match job {
            Job::Profile(user, scope, p) => {
                tx.prepare_cached("INSERT OR REPLACE INTO profile VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13)")?.execute(params![
                    user, scope, p.rating, p.deviation, p.volatility, p.total.wins, p.total.losses, p.total.disconnects, p.season,
                    p.month.wins, p.month.losses, p.month.disconnects, p.updated as i64
                ])?;
                tx.prepare_cached("INSERT OR REPLACE INTO score VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)")?.execute(params![
                    p.season, scope, user, p.shown(), p.month.wins, p.month.losses, p.month.disconnects, p.updated as i64
                ])?;
            }
            Job::Name(user, name) => {
                tx.prepare_cached("INSERT OR REPLACE INTO player VALUES (?1, ?2)")?.execute(params![user, name])?;
            }
            Job::Country(user, country) => {
                tx.prepare_cached("INSERT OR REPLACE INTO country VALUES (?1, ?2)")?.execute(params![user, country])?;
            }
            Job::Look(user, scope, (chara, costume)) => {
                tx.prepare_cached("INSERT OR REPLACE INTO look VALUES (?1, ?2, ?3, ?4)")?.execute(params![user, scope, chara, costume])?;
            }
            Job::Flush(_) => {}
        }
    }
    tx.commit()
}

fn write_loop(mut db: Connection, rx: Receiver<Job>) {
    // Whatever waits is written in one transaction.
    while let Ok(first) = rx.recv() {
        let jobs: Vec<Job> = std::iter::once(first).chain(rx.try_iter()).collect();
        if let Err(e) = save(&mut db, &jobs) {
            eprintln!("ERROR ranked store: {} change(s) not saved: {e}", jobs.len());
        }
        for job in jobs {
            if let Job::Flush(done) = job {
                let _ = done.send(());
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn seasons_are_months() {
        assert_eq!(season(1_797_441_600), 323); // December 2026, as the game itself numbered it (live)
        assert_eq!(season_start(323), 1_796_083_200); // 2026-12-01
        for s in 300..700 {
            let start = season_start(s);
            assert_eq!((season(start), season(start - 1)), (s, s - 1), "{s}");
        }
    }

    /// The scores two games registered after two matches (live, 2026-12-16).
    #[test]
    fn scores_are_the_games_own() {
        let p = |rating, wins, disconnects| Profile { rating, month: Record { wins, losses: 9, disconnects }, ..Default::default() }.shown();
        assert_eq!([p(1797.56, 1, 0), p(2202.44, 5, 0), p(1779.9, 1, 0), p(2220.1, 6, 0)], [2400, 2952, 2376, 2978]);
        assert_eq!([p(1500.0, 0, 0), p(1500.0, 0, 1), p(1500.0, 0, 50), p(1500.0, 999, 0), p(9000.0, 0, 0)], [2000, 1970, 1700, 2999, 9999]);
    }

    #[test]
    fn a_file_keeps_everything_across_restarts() {
        let dir = std::env::temp_dir().join(format!("mtfmp-ranked-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("ranked.db");
        let _ = std::fs::remove_file(&path);
        let won = Profile { rating: 2100.0, season: 323, total: Record { wins: 2, losses: 1, disconnects: 0 }, updated: 9, ..Default::default() };
        {
            let s = Store::open(&path).unwrap();
            assert_eq!(s.get(SCOPES[0], "a"), Profile::default());
            s.note_name("a", "Ann");
            s.note_country("a", "BR");
            s.note_look("a", SCOPES[0], (3, 1));
            s.set(SCOPES[0], "a", Profile { season: 322, rating: 1990.0, ..won });
            s.set(SCOPES[0], "a", won);
            s.set(SCOPES[0], "b", Profile { rating: 2200.0, ..won });
        }
        let s = Store::open(&path).unwrap();
        assert_eq!(s.get(SCOPES[0], "a"), won);
        assert_eq!((s.country("a"), s.look("a", SCOPES[0]), s.look("a", SCOPES[1])), (Some("BR".into()), Some((3, 1)), None));
        let line = |r: &Ranked| (r.rank, r.user.clone(), r.name.clone(), r.score);
        let now: Vec<_> = s.ranking(323, SCOPES[0]).iter().map(line).collect();
        assert_eq!(now, [(1, "b".into(), String::new(), 2933), (2, "a".into(), "Ann".into(), 2800)]);
        assert_eq!(s.ranking(322, SCOPES[0]).iter().map(line).collect::<Vec<_>>(), [(1, "a".into(), "Ann".into(), 2653)]);
        assert!(s.ranking(323, SCOPES[1]).is_empty());
        assert_eq!((s.oldest(), Store::default().oldest()), (Some(322), None));
        drop(s);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
