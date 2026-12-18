# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
"""Wraps npln/mod-core/tests/fake_seat.py so GET /seat/v1/status includes a test lobbyCa PEM.

usage: python -I seat_with_ca.py <fake_seat.py> <portfile>
"""
import base64
import importlib.util
import sys

DER = bytes([0x30, 0x82, 0x01, 0x0B, 0xCA, 0xFE, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06])
PEM = "-----BEGIN CERTIFICATE-----\n" + base64.b64encode(DER).decode() + "\n-----END CERTIFICATE-----\n"

spec = importlib.util.spec_from_file_location("fake_seat", sys.argv[1])
fake = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fake)
orig_send = fake.Handler.send


def send_with_ca(self, status, body=None, headers=None):
    if isinstance(body, dict):
        if "lobbyEndpoint" in body:
            body = dict(body, lobbyCa=PEM, lobbyEndpoint="127.0.0.1:8905")
        if isinstance(body.get("ticket"), dict) and "lobby" in body["ticket"]:
            t = dict(body["ticket"], lobby="127.0.0.1:8905")
            body = dict(body, ticket=t)
    orig_send(self, status, body, headers)


fake.Handler.send = send_with_ca
sys.argv[1:] = sys.argv[2:]
fake.main()
