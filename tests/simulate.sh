#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
bin=${ALIEN_LIGHTS_CTL:-"$repo_dir/build/alien-lights-ctl"}
[ -x "$bin" ] || {
  echo "build the helper first: make" >&2
  exit 1
}
command -v jq >/dev/null || {
  echo "jq is required for the tests" >&2
  exit 1
}

work=$(mktemp -d "${TMPDIR:-/tmp}/alien-lights-test.XXXXXX")
trap 'rm -rf "$work"' EXIT
state_dir="$work/state"

ctl() {
  "$bin" --simulate --state-dir "$state_dir" "$@"
}

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

json() {
  ctl --json "$@"
}

expect_mode() {
  local want=$1
  local got
  got=$(json status | jq -r .mode)
  [ "$got" = "$want" ] || fail "expected mode $want, got $got"
}

# 1. Unknown state is the starting point.
expect_mode unknown

# 2. Explicit off from unknown.
json off | jq -e '.ok == true and .mode == "off" and .brightness == 0' >/dev/null
expect_mode off

# 3. On sets full brightness.
json on | jq -e '.ok == true and .mode == "on" and .brightness == 100' >/dev/null

# 4. Dim keeps the level; toggle remembers it.
json dim 25 | jq -e '.ok == true and .mode == "dim" and .brightness == 25' >/dev/null
json toggle | jq -e '.mode == "off"' >/dev/null
json toggle | jq -e '.mode == "dim" and .brightness == 25' >/dev/null

# 5. Boundaries collapse into off/on.
json dim 0 | jq -e '.mode == "off" and .brightness == 0' >/dev/null
json dim 100 | jq -e '.mode == "on" and .brightness == 100' >/dev/null

# 6. Invalid input is rejected without touching the cache.
before=$(cat "$state_dir/state")
if json dim 101 >/dev/null 2>&1; then fail "dim 101 was accepted"; fi
after=$(cat "$state_dir/state")
[ "$before" = "$after" ] || fail "invalid dim changed the persisted state"
if json dim abc >/dev/null 2>&1; then fail "dim abc was accepted"; fi

# 7. Status reports the controller identity in simulation.
json status | jq -e '.ok == true and .present == true and .simulated == true and .zones == 70' >/dev/null

# 8. State file is private.
perm=$(stat -c %a "$state_dir/state")
[ "$perm" = "600" ] || fail "state file mode is $perm, expected 600"

# 9. A corrupt cache degrades to unknown instead of guessing.
printf 'version=nope\n' >"$state_dir/state"
expect_mode unknown

# 10. Concurrent commands serialize on the lock. An even number of toggles
#     from off must end off.
json on >/dev/null
json off >/dev/null
pids=()
for _ in $(seq 1 8); do
  json toggle >/dev/null &
  pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
expect_mode off

# 11. A rejected argument still exits nonzero.
json dim 101 >/dev/null 2>&1 && fail "invalid dim exited zero"

echo "simulate: all checks passed"
