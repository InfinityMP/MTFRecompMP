#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
"""The release's two files: native/build/release/<version>/mtfmp-mod-<version>.zip and SHA256SUMS.

    python tools/release/release.py [--zig PATH] [--skip-tests]

SHA256SUMS's first line is "# mtfmp <version>"; the updater checks the zip against it. There is no release without the
mod's App ID (APP_ID in native/build_plugin.py): Infinity would sign nobody in.
.github/workflows/release.yml runs this for a tag.
"""
import argparse
import hashlib
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "native"))
import build_plugin  # noqa: E402
BUILD = ROOT / "native" / "build"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--zig")
    ap.add_argument("--skip-tests", action="store_true")
    a = ap.parse_args()
    if not build_plugin.APP_ID.startswith(f"app_{build_plugin.GAME_ID}_"):
        sys.exit("no release: APP_ID in native/build_plugin.py is not the App ID from Infinity's site")
    v = (ROOT / "VERSION").read_text().strip()
    zig = ["--zig", a.zig] if a.zig else []
    py = [sys.executable, "-X", "utf8", str(ROOT / "native" / "build_plugin.py")]
    if not a.skip_tests:
        subprocess.run(py + ["--test"] + zig, check=True)
    subprocess.run(py + ["--target", "all", "--package"] + zig, check=True)
    out = BUILD / "release" / v
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    name = f"mtfmp-mod-{v}.zip"
    shutil.copy2(BUILD / name, out / name)
    digest = hashlib.sha256((out / name).read_bytes()).hexdigest()
    (out / "SHA256SUMS").write_text(f"# mtfmp {v}\n{digest}  {name}\n", encoding="utf-8", newline="\n")
    print("release files in", out)


if __name__ == "__main__":
    main()
