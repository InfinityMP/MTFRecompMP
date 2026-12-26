# MTFRecompMP

Online multiplayer for mtf-recompiled, through the game's own menus: Infinity accounts, friends, and
community servers listed by Beholder. Part of [InfinityMP](https://github.com/InfinityMP).

## Play

1. Install [InfinityMP's mtf-recompiled](https://github.com/InfinityMP/mtf-recompiled/releases) (1.1.0 or newer: it
   loads mods) and set it up with your own copy of the game.
2. Download `mtfmp-mod-<version>.zip` from [Releases](https://github.com/InfinityMP/MTFRecompMP/releases) and extract it into
   mtf-recompiled's `mods` folder. Enable MTFRecompMP in the mods menu.
3. In the mod's menu, create your gamertag and choose a server.
4. Go online from the game's own menu.

The mod updates itself (Stable or Alpha channel).

## Host a server

    cp .env.example .env      # set MTFMP_PUBLIC_IP
    docker compose up -d --build

Or build `rust/` and run `server host --public-ip <your IP>`. Use `--beholder`, `--region`, and `--privacy` for a public listing and policy; persistent custom settings (such as `[registry] reserved_names`, `[lobby] ban_enforce`, or `[lobby.policy] join_at_start_secs`) go into `server.local.toml` inside the data directory so `server host` merges them into `server.toml` on every start. `server host --help` lists every option.

Ranked Match ratings and rankings are the server's own. They are in `ranked.db` in the data directory: back it up.

## Build

    git submodule update --init
    rustup target add x86_64-unknown-linux-gnu
    cargo install cargo-zigbuild
    python native/build_plugin.py --test
    python native/build_plugin.py --target all --package
    cargo build --release --manifest-path rust/Cargo.toml

Zig 0.15 builds the mod for Windows and Linux from one Windows PC, and Rust builds Infinity's library
([infinity-sdk](https://github.com/InfinityMP/infinity-sdk)) for it. `--test` also has made-up players meet on this mod's
server, with a whole Infinity on your computer. The server is Rust on the shared
[NobodyPlaysLonelyNow](https://github.com/InfinityMP/NobodyPlaysLonelyNow) engine.

## Rules

- No game data in this repository: code only.
- Nothing here contacts the official servers of a platform or a game studio.
- Not affiliated with, endorsed by or connected to the game's platform holder, publisher or developer.

## License

GNU AGPL-3.0-or-later (`LICENSE`). Until 0.2.0 it was GPL-3.0-or-later. `NOTICE.md` says where the code comes from.

Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow. Its terms are the GNU
AGPL-3.0-or-later plus its `ADDITIONAL-TERMS.md` (in `npln/`). A server you run from this code is under the AGPL: players who
use it over the network must be offered its source.
