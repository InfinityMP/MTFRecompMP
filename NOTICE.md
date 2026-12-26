# Notice

MTFRecompMP, Copyright (C) 2026 its contributors (Sven Dawitz, anarqz). GNU AGPL-3.0-or-later (`LICENSE`).

Relicensed from GPL-3.0-or-later to AGPL-3.0-or-later on 2026-12-17 with the agreement of every author (Sven Dawitz,
anarqz). Releases up to and including 0.2.0 stay under GPL-3.0-or-later.

Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow

- `npln/` is NobodyPlaysLonelyNow, a git submodule, under the GNU AGPL-3.0-or-later with the additional terms in
  `npln/ADDITIONAL-TERMS.md`. The mod links its mod core (`npln/mod-core`) under the mod core's additional permission
  (section 3 of those terms). The mod shows the attribution line, the license and where the source is on its About
  page, and the server prints it at start and with `--version`.
- `infinity-sdk/` is the Infinity SDK (https://github.com/InfinityMP/infinity-sdk), a git submodule, under its own license.
  The mod is built with its `parts/`, and its library is in the mod's folder with the licenses of everything in it
  (`infinity-licenses.txt`).
- `rust/`, `deploy/docker/`, `compose.yaml`, `.env.example`, `.github/workflows/release.yml`, `tools/release/` and
  `native/build_plugin.py` come from the NobodyPlaysLonelyNow `recomp-online-mod` skill's template.
- `native/src/mtf_plugin.h` and `native/src/mtf_ui.h` are vendored from mtf-recompiled
  (https://github.com/InfinityMP/mtf-recompiled) under its own license.
- Third-party Rust crates are under their own licenses (MIT or Apache-2.0); see `rust/Cargo.lock`.
