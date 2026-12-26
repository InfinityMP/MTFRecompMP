#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
"""Build the MTFRecompMP mod for mtf-recompiled with zig cc.

    python native/build_plugin.py [--target windows|linux|all] [--package] [--install GAMEDIR] [--debug] [--zig PATH]
    python native/build_plugin.py --test

Writes native/build/mods/mtfmp/ (mod.json, plugin/mtfmp.dll|libmtfmp.so, i18n/<lang>.json, assets/, hooks.txt,
CHANGELOG.md, the mod's updater and Infinity's library) and, with --package, native/build/mtfmp-mod-<VERSION>.zip, which extracts into
mtf-recompiled's mods folder and is the asset the updater downloads. --install copies the mod folder into
GAMEDIR/mods/. --test builds and runs native/tests/test_plugin.c against a fake runtime and fake_seat.py, and
native/tests/online.py, which has two players meet on this mod's own server with a whole Infinity on this computer.

Two git submodules (git submodule update --init): infinity-sdk, the player's account, friends, server list, updater and bug
report; and npln/mod-core, the client of the seat server. Needs Zig 0.15+ and Rust, and for the Linux library
cargo-zigbuild (cargo install cargo-zigbuild) and rustup target add x86_64-unknown-linux-gnu.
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
SDK = ROOT / "infinity-sdk"
if not (SDK / "parts" / "parts.py").exists():
    sys.exit("infinity-sdk is not here: git submodule update --init")
sys.dont_write_bytecode = True
sys.path[:0] = [str(CORE_DIR), str(SDK / "parts")]
import modcore  # noqa: E402
import parts  # noqa: E402

MOD_ID = "mtfmp"
GAME_ID = "mtfrecompmp"          # at Infinity
# The App ID of the mod's app on Infinity's site, app_mtfrecompmp_...: no secret. The game's id alone does for infinity-dev,
# not for Infinity: release.py makes no release with it.
APP_ID = GAME_ID
MOD_NAME = "MTFRecompMP"
MOD_REPO = "InfinityMP/MTFRecompMP"   # the updater's GitHub repo
RUNTIME_NAME = "mtf-recompiled"
ENV = "MTFMP"
PRODUCT = [*modcore.product_defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV, runtime=RUNTIME_NAME, game=GAME_ID),
           *parts.defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV), f'-D{ENV}_APP_ID="{APP_ID}"']

SOURCES = [
    "plugin.c",
    "config.c",
    "log.c",
    "i18n.c",
    "core_host.c",
    "ui.c",
    "ui_online.c",
    "net.c",
    "own.c",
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
INCLUDE = ["-I", str(SRC), "-I", str(modcore.SRC), "-I", str(SDK / "include"), "-I", str(SDK / "parts" / "include")]
# What is taken of the mod core: the seat server's client, and the system layer under it
SEAT_CLIENT = {
    "windows": (["seatapi.c", "plat_win.c", "plat_http_win.c", "plat_files_win.c", "plat_secret_win.c"], ["-lws2_32", "-lwinhttp", "-lcrypt32"]),
    "linux": (["seatapi.c", "plat_posix.c", "plat_http_posix.c", "plat_files_posix.c", "plat_secret_posix.c"], ["-lpthread", "-ldl"]),
}
# Infinity's library: Rust's target, how cargo names it, and the file in the mod's folder. Not in plugin/: the runtime
# loads whatever is in there as a plugin.
LIBRARY = {
    "windows": ("x86_64-pc-windows-msvc", "infinity.dll"),
    "linux": ("x86_64-unknown-linux-gnu.2.31", "libinfinity.so"),
}

C_STRING = r'"(?:[^"\\\n]|\\.)*"'
MOD_KEY_RE = re.compile(rf'\bK\(\s*({C_STRING})\s*,\s*((?:{C_STRING}\s*)+)\)')
HOLE_RE = re.compile(r'\{[A-Za-z_][A-Za-z0-9_]*\}')


def version():
    return (ROOT / "VERSION").read_text(encoding="utf-8").strip()


def library_licenses(out):
    """What Infinity's library is made of, with everybody's license texts: into one file beside it."""
    crates = {}
    for triple in ("x86_64-pc-windows-msvc", "x86_64-unknown-linux-gnu"):
        said = subprocess.run(["cargo", "metadata", "--locked", "--format-version", "1", "--filter-platform", triple],
                              check=True, cwd=SDK, stdout=subprocess.PIPE).stdout
        meta = json.loads(said)
        packages = {p["id"]: p for p in meta["packages"]}
        nodes = {n["id"]: n for n in meta["resolve"]["nodes"]}
        todo = [i for i, p in packages.items() if p["name"] == "infinity"]
        while todo:
            i = todo.pop()
            if i in crates:
                continue
            crates[i] = packages[i]
            todo += [d["pkg"] for d in nodes[i]["deps"] if any(k["kind"] is None for k in d["dep_kinds"])]
    lines, texts = [], {}
    for p in sorted(crates.values(), key=lambda p: (p["name"], p["version"])):
        folder = pathlib.Path(p["manifest_path"]).parent
        files = [f for f in sorted(folder.iterdir()) if f.is_file() and re.match(r"(?i)(licen[cs]e|copying|notice|unlicense)", f.name)]
        if not files and p["source"] is None or "git+" in (p["source"] or ""):   # one of a repository's: its license is at the top
            up = next((d for d in folder.parents if (d / "LICENSE").exists()), None)
            files = files or ([up / "LICENSE"] if up else [])
        named = f"{p['name']} {p['version']}"
        lines.append(f"{named}: {p['license'] or 'see its text'}" + (f", {p['repository']}" if p["repository"] else ""))
        for f in files:
            texts.setdefault(f.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").strip(), []).append(named)
    # and what the mod and its updater take of the SDK in C
    theirs = (SDK / "parts" / "src" / "qrcodegen.c").read_text(encoding="utf-8").replace("\r\n", "\n")
    notice = next(c for c in re.findall(r"/\*(.*?)\*/", theirs, re.S) if "Copyright" in c)
    notice = "\n".join(line.strip().removeprefix("*").strip() for line in notice.strip().splitlines())
    for named, text in (("Infinity SDK, parts", (SDK / "parts" / "LICENSE").read_text(encoding="utf-8").replace("\r\n", "\n").strip()),
                        ("QR Code generator library", notice)):
        texts.setdefault(text, []).append(named)
    said = [f"The mod and its updater have parts of the Infinity SDK (MIT, https://github.com/InfinityMP/infinity-sdk) in them, with the "
            "QR Code generator library (MIT, https://www.nayuki.io/page/qr-code-generator-library).", "",
            "Infinity's library (infinity.dll, libinfinity.so) is built from these:", "", *lines]
    for text, of in texts.items():
        said += ["", "=" * 100, ", ".join(dict.fromkeys(of)), "=" * 100, "", text]
    out.write_text("\n".join(said) + "\n", encoding="utf-8", newline="\n")
    print(f"licenses: {len(crates)} crates, {len(texts)} texts", flush=True)


def core_sources(target):
    client, libs = SEAT_CLIENT[target]
    system = parts.SYSTEM[target]
    optional = [s for part in ("page", "update", "report") for s in parts.PARTS[part]]
    sources = [modcore.SRC / s for s in client] + [SDK / "parts" / s for s in [*optional, *system["sources"], *system["http"]]]
    return [str(s) for s in sources], list(dict.fromkeys(libs + system["link"]))


def build_library(zig, target):
    """Infinity's library from the SDK's source, into rust/target with the server's build. Returns the file."""
    triple, name = LIBRARY[target]
    tool = ["cargo", "zigbuild"] if target == "linux" else ["cargo", "build"]
    env = dict(os.environ, CARGO_ZIGBUILD_ZIG_PATH=str(zig))
    cmd = [*tool, "--release", "--locked", "-p", "infinity", "--target", triple, "--target-dir", str(ROOT / "rust" / "target")]
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, cwd=SDK, env=env)   # in its own folder: .cargo/config.toml is there
    return ROOT / "rust" / "target" / triple.removesuffix(".2.31") / "release" / name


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
    if parts.check_texts():
        sys.exit(1)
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
            merged.update(json.loads((SDK / "parts" / "texts" / f"{lang}.json").read_text(encoding="utf-8")))   # infinity.*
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
    triple, ext, extra = parts.UPDATER_TARGETS[target]
    out = mod_dir() / f"{MOD_ID}-updater{ext}"
    out.parent.mkdir(parents=True, exist_ok=True)
    run(parts.updater_command(zig, out, triple, extra, parts.defines(id=MOD_ID, name=MOD_NAME, repo=MOD_REPO, env=ENV)))
    for junk in mod_dir().glob("*.pdb"):
        junk.unlink()
    if target == "linux":
        (mod_dir() / f"{MOD_ID}-updater.sh").write_bytes((SDK / "parts" / "updater" / "updater.sh").read_bytes().replace(b"\r\n", b"\n"))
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
    print(f"catalogs: staged {n_langs} languages ({n_keys} mod keys + infinity.*)", flush=True)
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
    core, libs = core_sources(target)
    out = BUILD / "tests" / ("test_plugin.exe" if target == "windows" else "test_plugin")
    out.parent.mkdir(parents=True, exist_ok=True)
    tests = [HERE / "tests" / "test_plugin.c"]
    cmd = [zig, "cc", "-O1", "-g", *WARN, *INCLUDE, *PRODUCT, "-DMTFMP_TESTING",
           f'-D{ENV}_VERSION="{version()}"', "-o", out, *tests,
           *[SRC / s for s in SOURCES], *core]
    if target == "linux":
        cmd += ["-D_GNU_SOURCE="]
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
            # never the real Infinity, nor the accounts of whoever runs this
            env.update(INFINITY_ACCOUNTS_DIR=str(pathlib.Path(tmp) / "accounts"), INFINITY_IDENTITY="http://127.0.0.1:9",
                       INFINITY_BEHOLDER="http://127.0.0.1:9", INFINITY_RECORDS="http://127.0.0.1:9")
            env.pop("INFINITY_PLAY", None)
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

    # The same program with the real library, on this mod's server and a whole Infinity on this computer
    library = build_library(zig, target)
    exe = ".exe" if target == "windows" else ""
    builds = ROOT / "rust" / "target"
    for cwd, package in ((SDK, "infinity-dev"), (ROOT / "rust", "mtfmp-server")):
        cmd = ["cargo", "build", "--locked", "-p", package, "--target-dir", str(builds)]
        print("+", " ".join(cmd), flush=True)
        subprocess.run(cmd, check=True, cwd=cwd)
    sys.path.insert(0, str(HERE / "tests"))
    import online
    online.run(out, library, builds / "debug" / f"server{exe}", builds / "debug" / f"infinity-dev{exe}")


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
        shutil.copy2(build_library(zig, t), mod_dir() / LIBRARY[t][1])
    library_licenses(mod_dir() / "infinity-licenses.txt")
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
