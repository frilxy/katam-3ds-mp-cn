#!/usr/bin/env bash
# locked.sh COMMAND...   Run COMMAND while nobody else regenerates or compiles build/web's sources.
# Nested calls run directly. A lock whose owner is gone is taken over.
set -u
[ -n "${KATAM_LOCKED:-}" ] && exec "$@"
lock="$(cd "$(dirname "$0")/.." && pwd)/build/web-sources.lock"
mkdir -p "$(dirname "$lock")"
waited=0
until ln -s "$$" "$lock" 2>/dev/null; do
  owner=$(readlink "$lock" 2>/dev/null) || continue
  if ! kill -0 "$owner" 2>/dev/null; then
    [ "$(readlink "$lock" 2>/dev/null)" = "$owner" ] && rm -f "$lock"
    continue
  fi
  [ $waited = 0 ] && echo "waiting for the game sources (process $owner)" >&2
  waited=$((waited + 1))
  [ $waited -gt 600 ] && { echo "gave up waiting for process $owner" >&2; exit 75; }
  sleep 1
done
trap 'rm -f "$lock"' EXIT
trap 'exit 130' INT TERM
KATAM_LOCKED=1 "$@"
