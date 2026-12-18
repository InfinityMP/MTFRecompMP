#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the MTFRecompMP contributors. Part of MTFRecompMP: https://github.com/InfinityMP/MTFRecompMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
set -euo pipefail

data=${MTFMP_DATA:-/data}
config=$data/server.toml
uid=${PUID:-10001}
gid=${PGID:-10001}

fail() {
  printf 'mtfmp: %s\n' "$*" >&2
  exit 1
}

[[ $uid =~ ^[0-9]+$ ]] || fail "PUID must be a number"
[[ $gid =~ ^[0-9]+$ ]] || fail "PGID must be a number"

run=()
if [ "$(id -u)" -eq 0 ]; then
  mkdir -p "$data"
  find "$data" \( ! -user "$uid" -o ! -group "$gid" \) -exec chown -h "$uid:$gid" {} +
  run=(setpriv --reuid="$uid" --regid="$gid" --clear-groups --)
fi

if [ $# -gt 0 ]; then
  exec "${run[@]}" "$@"
fi

case ${MTFMP_ANNOUNCE:-false} in
  [Tt]rue) beholder=${MTFMP_BEHOLDER:-https://beholder.infinitymp.dev} ;;
  [Ff]alse) beholder=none ;;
  *) fail "MTFMP_ANNOUNCE must be true or false" ;;
esac

privacy=none
if [ -s "$data/privacy.md" ]; then
  privacy=privacy.md
fi

if [ -n "${MTFMP_DOMAIN:-}" ]; then
  export MTFMP_ENDPOINT=${MTFMP_ENDPOINT:-https://$MTFMP_DOMAIN}
  export MTFMP_SEAT_BIND=${MTFMP_SEAT_BIND:-127.0.0.1:7000}
fi
export MTFMP_SEAT_BIND=${MTFMP_SEAT_BIND:-0.0.0.0:7000}
export MTFMP_ENDPOINT=${MTFMP_ENDPOINT:-none}
export MTFMP_IDENTITY=${MTFMP_IDENTITY:-none}

# Regenerates server.toml from env/host.toml and merges $data/server.local.toml on every start.
"${run[@]}" server host --init-only --data "$data" \
  --beholder "$beholder" --region "${MTFMP_REGION:-none}" --privacy "$privacy"

"${run[@]}" server seat "$config" &
"${run[@]}" server lobby "$config" &
wait -n
