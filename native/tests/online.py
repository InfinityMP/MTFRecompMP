# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
"""Players with Infinity accounts on this mod's own server, all on this computer: a whole Infinity (infinity-sdk's
infinity-dev, ports 7461 to 7464), the server's seats and lobby on 127.0.0.1, and tests/test_plugin.c as each player with
Infinity's real library. The players are made up, and everything is in one temporary folder.

Run by build_plugin.py --test, which builds the parts.
"""
import http.server
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import urllib.error
import urllib.request

GAME = "mtfrecompmp"
SEAT = "http://mtfmp.localhost:7470"   # a name, as Infinity lists no server at an address like 127.0.0.1


def answers(url, process, seconds=30):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if process.poll() is not None:
            raise RuntimeError(f"it ended with {process.returncode} before {url} answered")
        try:
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(url, timeout=2):
                return
        except urllib.error.HTTPError:
            return   # an answer too
        except OSError:
            time.sleep(0.2)
    raise RuntimeError(f"{url} never answered")


class Lists(http.server.BaseHTTPRequestHandler):
    """The network's Beholder, with servers in its list."""

    def log_message(self, *_):
        pass

    def do_GET(self):
        self.answer(None)

    def do_POST(self):
        self.answer(self.rfile.read(int(self.headers.get("content-length") or 0)))

    do_PUT = do_POST
    do_DELETE = do_GET

    def answer(self, body):
        if self.path.split("?")[0].endswith("/listings"):
            def item(n, name, official, endpoint):
                return {"id": f"S{n}", "name": name, "region": "test", "version": "1", "players": n, "capacity": 50,
                        "endpoint": endpoint, "official": official, "meta": {}}
            status, said = 200, json.dumps({"kind": "server", "items": [
                item(0, "Down, and official", True, "http://gone.localhost:9"), item(1, "Alive", False, SEAT)]}).encode()
        else:
            headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "content-length", "connection")}
            ask = urllib.request.Request("http://127.0.0.1:7462" + self.path, body, headers, method=self.command)
            try:
                with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(ask, timeout=40) as r:
                    status, said = r.status, r.read()
            except urllib.error.HTTPError as e:
                status, said = e.code, e.read()
        self.send_response(status)
        self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(said)))
        self.end_headers()
        self.wfile.write(said)


def run(player_exe, library, server_exe, dev_exe):
    """Raises when something isn't as it should be."""
    try:
        socket.gethostbyname("mtfmp.localhost")
    except OSError:
        raise RuntimeError("this system doesn't know names under .localhost: add \"127.0.0.1 mtfmp.localhost\" to its hosts file") from None
    started = []
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        tmp = pathlib.Path(tmp)
        env = dict(os.environ, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1", TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp))
        for name in [n for n in env if n.startswith(("MTFMP_", "INFINITY_"))]:
            del env[name]
        logs = tmp / "logs"
        logs.mkdir()

        def start(name, cmd, cwd=tmp, **more):
            log = open(logs / f"{name}.log", "wb")
            p = subprocess.Popen([str(c) for c in cmd], cwd=cwd, stdout=log, stderr=subprocess.STDOUT, **{"env": env, **more})
            started.append(p)
            return p

        lists = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Lists)
        threading.Thread(target=lists.serve_forever, daemon=True).start()
        try:
            network = start("network", [dev_exe, "servers", GAME], stdin=subprocess.PIPE)
            answers("http://127.0.0.1:7461/", network)

            def tell(line):
                network.stdin.write(line.encode() + b"\n")
                network.stdin.flush()

            tell("friends Ann Bob")
            tell("ban Cid")
            data = tmp / "server"
            subprocess.run([str(server_exe), "host", "--public-ip", "127.0.0.1", "--name", "test", "--seat-bind", "127.0.0.1:7470",
                            "--identity", "http://127.0.0.1:7461", "--endpoint", SEAT, "--data", str(data), "--init-only"],
                           check=True, env=env, cwd=tmp, stdout=subprocess.DEVNULL)
            toml = (data / "server.toml").read_text(encoding="utf-8").replace('"0.0.0.0', '"127.0.0.1')
            assert "beholder_url" not in toml, "it would announce itself"
            (data / "test.toml").write_text(toml, encoding="utf-8")
            seat = start("seat", [server_exe, "seat", "test.toml"], cwd=data)
            lobby = start("lobby", [server_exe, "lobby", "test.toml"], cwd=data)
            answers(SEAT + "/seat/v1/status", seat)

            def play(player, role):
                folder = tmp / f"player-{role}"
                folder.mkdir()
                shutil.copy2(library, folder / library.name)
                me = [player_exe, "online", folder, role, SEAT]
                if role != "fresh":
                    return start(role, [dev_exe, "play", player, *me])
                return start(role, me, env=dict(env, INFINITY_IDENTITY="http://127.0.0.1:7461", INFINITY_RECORDS="http://127.0.0.1:7464",
                             INFINITY_BEHOLDER=f"http://127.0.0.1:{lists.server_port}", INFINITY_ACCOUNTS_DIR=str(tmp / "infinity-dev" / player.lower())))

            wrong = []
            for together in ([("Ann", "host"), ("Bob", "guest")], [("Cid", "banned"), ("new", "nobody"), ("Dan", "fresh")]):
                playing = [(role, play(player, role)) for player, role in together]
                for role, p in playing:
                    try:
                        if p.wait(timeout=120):
                            wrong.append(role)
                    except subprocess.TimeoutExpired:
                        wrong.append(role)
            for name, p in (("network", network), ("seat", seat), ("lobby", lobby)):
                if p.poll() is not None:
                    wrong.append(name)
            said = {f.stem: f.read_text(encoding="utf-8", errors="replace") for f in logs.glob("*.log")}
            for role in ("host", "guest", "banned", "nobody", "fresh"):
                print("".join(line + "\n" for line in said[role].splitlines() if line.startswith(role + ": ")), end="")
            ids = [re.search(r"id ([0-9a-f]{16})", said[r]) for r in ("host", "guest")]
            if not all(ids) or ids[0][1] == ids[1][1] or "0" * 16 in (ids[0][1], ids[1][1]):
                wrong.append("the players' ids")
            if wrong:
                raise RuntimeError("wrong: " + ", ".join(wrong))
        except Exception:
            for f in [*sorted(logs.glob("*.log")), *sorted(tmp.glob("player-*/mtfmp.log"))]:
                print(f"---- {f.parent.name}/{f.name}\n{f.read_text(encoding='utf-8', errors='replace')[-6000:]}")
            raise
        finally:
            lists.shutdown()
            lists.server_close()
            for p in reversed(started):
                if p.poll() is None:
                    p.kill()
                p.wait()
    print("mtfmp online tests: ok")
