#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
"""Build the MTFRecompMP mod for mtf-recompiled with zig cc.

    python native/build_plugin.py [--target windows|linux|all] [--package] [--install GAMEDIR] [--debug] [--zig PATH]
    python native/build_plugin.py --test

Writes native/build/mods/mtfmp/ (mod.json, plugin/mtfmp.dll|libmtfmp.so, i18n/<lang>.json, assets/, hooks.txt,
CHANGELOG.md, and the mod's updater) and, with --package, native/build/mtfmp-mod-<VERSION>.zip, which extracts into
mtf-recompiled's mods folder and is the asset the updater downloads. --install copies the mod folder into
GAMEDIR/mods/. --test builds and runs native/tests/test_plugin.c against a fake runtime and fake_seat.py.

The game-independent modules are the NPLN mod core's (npln/mod-core, a git submodule: git submodule update --init),
compiled into the same library as MTFRecompMP (PRODUCT). Needs Zig 0.15+.
"""
import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
SRC = HERE / "src"
BUILD = HERE / "build"
PACKAGE = HERE / "package"
I18N = PACKAGE / "i18n"
CORE_DIR = ROOT / "npln" / "mod-core"
if not (CORE_DIR / "modcore.py").exists():
    sys.exit("npln/mod-core is not here: git submodule update --init")
sys.dont_write_bytecode = True
sys.path.insert(0, str(CORE_DIR))
import modcore  # noqa: E402

MOD_ID = "mtfmp"
GAME_ID = "mtfrecompmp"          # at Beholder and the Identity Provider (no hyphens)
MOD_NAME = "MTFRecompMP"
MOD_REPO = "InfinityMP/MTFRecompMP"   # the updater's GitHub repo
RUNTIME_NAME = "mtf-recompiled"
ENV = "MTFMP"
PRODUCT = modcore.product_defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV, runtime=RUNTIME_NAME, game=GAME_ID)

SOURCES = [
    "plugin.c",
    "config.c",
    "log.c",
    "i18n.c",
    "core_host.c",
    "ui.c",
    "hostmap.c",
    "fiber.c",
    "seat.c",
    "netsock.c",
    "online.c",
    "nettrace.c",
]
# Linux: glibc 2.31, so the library also loads on older distributions and container runtimes.
TARGETS = {"windows": ("x86_64-windows-gnu", f"{MOD_ID}.dll"), "linux": ("x86_64-linux-gnu.2.31", f"lib{MOD_ID}.so")}
WARN = ["-Wall", "-Wextra", "-Werror", "-std=c11"]
INCLUDE = ["-I", str(SRC), "-I", str(modcore.SRC)]

C_STRING = r'"(?:[^"\\\n]|\\.)*"'
MOD_KEY_RE = re.compile(rf'\bK\(\s*({C_STRING})\s*,\s*((?:{C_STRING}\s*)+)\)')
HOLE_RE = re.compile(r'\{[A-Za-z_][A-Za-z0-9_]*\}')


def version():
    return (ROOT / "VERSION").read_text(encoding="utf-8").strip()


def core_sources(target):
    plat, libs = modcore.PLAT[target]
    return [str(modcore.SRC / s) for s in modcore.SOURCES + plat], libs


def mod_dir():
    return BUILD / "mods" / MOD_ID


def run(cmd):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], check=True)


def source_mod_texts():
    texts = {}
    for p in sorted(SRC.glob("*.[ch]")):
        clean = re.sub(r"(?m)^[ \t]*//.*$", "", p.read_text(encoding="utf-8"))
        for m in MOD_KEY_RE.finditer(clean):
            key = json.loads(m.group(1))
            val = "".join(json.loads(part) for part in re.findall(C_STRING, m.group(2)))
            if not key.startswith("mtfmp."):
                sys.exit(f"{p.name}: key {key!r} must start with 'mtfmp.'")
            if texts.setdefault(key, val) != val:
                sys.exit(f"{p.name}: duplicate differing English text for {key}")
    return texts


def check_and_merge_catalogs(out_i18n: pathlib.Path | None = None):
    problems = modcore.check_catalog()
    if problems:
        sys.exit("\n".join(f"npln catalog: {line}" for line in problems))

    texts = source_mod_texts()
    en_path = I18N / "en.json"
    if not en_path.exists():
        sys.exit(f"missing {en_path}")
    en = json.loads(en_path.read_text(encoding="utf-8"))
    faults = []
    for k in sorted(set(texts) - set(en)):
        faults.append(f"en.json: missing key {k}: {texts[k]!r}")
    for k in sorted(set(en) - set(texts)):
        faults.append(f"en.json: unused key {k}")
    for k, val in texts.items():
        if k in en and en[k] != val:
            faults.append(f"en.json: {k} differs from source ({en[k]!r} != {val!r})")

    langs = modcore.CATALOG_LANGS
    for p in sorted(I18N.glob("*.json")):
        lang = p.stem
        if lang not in langs:
            faults.append(f"{p.name}: unsupported catalog language")
            continue
        cat = json.loads(p.read_text(encoding="utf-8"))
        for k, val in cat.items():
            if k not in en:
                faults.append(f"{p.name}: unknown key {k}")
            elif val and sorted(HOLE_RE.findall(val)) != sorted(HOLE_RE.findall(en[k])):
                faults.append(f"{p.name}: {k} placeholders differ from en.json")
    if faults:
        sys.exit("\n".join(faults))

    if out_i18n is not None:
        out_i18n.mkdir(parents=True, exist_ok=True)
        for lang in langs:
            merged = {}
            core_cat = json.loads((modcore.I18N / f"{lang}.json").read_text(encoding="utf-8"))
            for k, v in core_cat.items():
                merged[f"npln.{k}"] = v
            local_path = I18N / f"{lang}.json"
            local_cat = json.loads(local_path.read_text(encoding="utf-8")) if local_path.exists() else {}
            for k, en_val in en.items():
                val = local_cat.get(k, "")
                merged[k] = val if val else en_val
            (out_i18n / f"{lang}.json").write_text(
                json.dumps(merged, indent=2, ensure_ascii=False) + "\n",
                encoding="utf-8",
            )
    return len(langs), len(texts)


def build(zig, target, debug):
    triple, name = TARGETS[target]
    out_dir = mod_dir() / "plugin"
    out_dir.mkdir(parents=True, exist_ok=True)
    out = out_dir / name
    core, libs = core_sources(target)
    cmd = [zig, "cc", "-target", triple, "-shared", "-fvisibility=hidden", "-O0" if debug else "-O2", "-g" if debug else "-s",
           *WARN, *INCLUDE, *PRODUCT, f'-D{ENV}_VERSION="{version()}"', "-o", out,
           *[SRC / s for s in SOURCES], *core]
    if target == "linux":
        cmd += ["-fPIC", "-D_GNU_SOURCE=", "-Wl,--no-undefined"]
    run(cmd + libs)
    for junk in list(out_dir.glob("*.lib")) + ([] if debug else list(out_dir.glob("*.pdb"))):
        junk.unlink()
    print("built", out, out.stat().st_size, "bytes", flush=True)


def build_updater(zig, target):
    triple, ext, extra = modcore.UPDATER_TARGETS[target]
    out = mod_dir() / f"{MOD_ID}-updater{ext}"
    out.parent.mkdir(parents=True, exist_ok=True)
    run(modcore.updater_command(zig, out, triple, extra, PRODUCT))
    for junk in mod_dir().glob("*.pdb"):
        junk.unlink()
    if target == "linux":
        (mod_dir() / f"{MOD_ID}-updater.sh").write_bytes(modcore.UPDATER_SH.read_bytes().replace(b"\r\n", b"\n"))
    print("built", out, out.stat().st_size, "bytes", flush=True)


def write_manifest():
    manifest = {
        "id": MOD_ID,
        "name": MOD_NAME,
        "version": version(),
        "api": 1,
        "game": ["1.1.1"],
        "has_plugin": True,
        "hooks": "hooks.txt",
        "description": "Online multiplayer for Mario Tennis Fever (mtf-recompiled) on community NPLN servers.",
        "homepage": f"https://github.com/{MOD_REPO}",
    }
    (mod_dir() / "mod.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    hooks = HERE / "hooks.txt"
    if hooks.exists():
        shutil.copy2(hooks, mod_dir() / "hooks.txt")


def copy_package():
    n_langs, n_keys = check_and_merge_catalogs(mod_dir() / "i18n")
    print(f"catalogs: staged {n_langs} languages ({n_keys} mod keys + npln.*)", flush=True)
    assets = PACKAGE / "assets"
    if assets.exists():
        shutil.copytree(assets, mod_dir() / "assets", dirs_exist_ok=True)
    shutil.copy2(ROOT / "CHANGELOG.md", mod_dir() / "CHANGELOG.md")


def package():
    """mtfmp-mod-<version>.zip: mod folder under mtfmp/, preserving Unix executable modes for Linux."""
    zpath = BUILD / f"{MOD_ID}-mod-{version()}.zip"
    runs = {f"{MOD_ID}-updater", f"{MOD_ID}-updater.sh"}
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(mod_dir().rglob("*")):
            if f.is_file():
                rel = f.relative_to(BUILD / "mods").as_posix()
                info = zipfile.ZipInfo.from_file(f, rel)
                info.compress_type = zipfile.ZIP_DEFLATED
                info.create_system = 3
                info.external_attr = (0o100000 | (0o755 if f.name in runs or f.suffix == ".so" else 0o644)) << 16
                z.writestr(info, f.read_bytes())
    print("packaged", zpath, flush=True)
    return zpath


def test(zig):
    """Build and run native/tests/test_plugin.c against a fake runtime + seat_with_ca.py."""
    n_langs, n_keys = check_and_merge_catalogs()
    print(f"catalogs: OK ({n_langs} languages, {n_keys} mod keys)", flush=True)
    target = "windows" if sys.platform == "win32" else "linux"
    plat, libs = modcore.PLAT[target]
    out = BUILD / "tests" / ("test_plugin.exe" if target == "windows" else "test_plugin")
    out.parent.mkdir(parents=True, exist_ok=True)
    tests = [HERE / "tests" / "test_plugin.c"]
    cmd = [zig, "cc", "-O1", "-g", *WARN, *INCLUDE, *PRODUCT, "-DMTFMP_TESTING",
           f'-D{ENV}_VERSION="{version()}"', "-o", out, *tests,
           *[SRC / s for s in SOURCES], *[modcore.SRC / s for s in modcore.SOURCES + plat]]
    if target == "linux":
        cmd += ["-D_GNU_SOURCE=", "-lpthread", "-ldl"]
    run(cmd + libs)

    with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as side:
        portfile = pathlib.Path(side) / "port-seat"
        seat = subprocess.Popen(
            [sys.executable, "-I", str(HERE / "tests" / "seat_with_ca.py"),
             str(modcore.TESTS / "fake_seat.py"), str(portfile)]
        )
        try:
            modcore.wait_portfile(portfile, seat, "fake_seat.py")
            env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", TEMP=tmp, TMP=tmp, TMPDIR=tmp)
            env.pop("MTFMP_DIRECTORY", None)
            env.pop("MTFMP_UPDATE_API", None)
            env.pop("MTFMP_DATA_DIR", None)
            env.pop("MTFMP_SEAT", None)
            env.pop("MTFMP_PIN_NAME", None)
            env.pop("MTFMP_PIN", None)
            env.pop("MTFMP_SERVER", None)
            r = subprocess.run([str(out), tmp, str(portfile)], env=env)
            if r.returncode != 0:
                sys.exit(r.returncode)
        finally:
            seat.kill()
            seat.wait()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", choices=["windows", "linux", "all"], default="all")
    ap.add_argument("--package", action="store_true")
    ap.add_argument("--install", metavar="GAMEDIR")
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--test", action="store_true")
    ap.add_argument("--zig")
    a = ap.parse_args()
    zig = modcore.zig_path(a.zig)
    if a.test:
        test(zig)
        return
    if mod_dir().exists():
        shutil.rmtree(mod_dir())
    for t in (["windows", "linux"] if a.target == "all" else [a.target]):
        build(zig, t, a.debug)
        build_updater(zig, t)
    write_manifest()
    copy_package()
    if a.package:
        package()
    if a.install:
        dest = pathlib.Path(a.install) / "mods" / MOD_ID
        shutil.copytree(mod_dir(), dest, dirs_exist_ok=True)
        print("installed", dest, flush=True)


if __name__ == "__main__":
    main()
