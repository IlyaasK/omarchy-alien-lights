#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

repo_dir=$(unset CDPATH; cd -- "$(dirname -- "$0")/.." && pwd)
bin=${ALIEN_LIGHTS_CTL:-"$repo_dir/build/alien-lights-ctl"}
state_test=${STATE_TEST:-"$repo_dir/build/state-test"}
[ -x "$bin" ] && [ -x "$state_test" ] || {
  echo "build the test helpers first: make test" >&2
  exit 1
}
command -v jq >/dev/null || { echo "jq is required for the tests" >&2; exit 1; }

"$state_test"

work=$(mktemp -d "${TMPDIR:-/tmp}/alien-lights-test.XXXXXX")
trap 'chmod -R u+rwX "$work" 2>/dev/null || true; rm -rf "$work"' EXIT
export XDG_STATE_HOME="$work/xdg"
state_dir="$XDG_STATE_HOME/alien-lights"
state_file="$state_dir/state"

json() { FAKE_USB="${FAKE_USB:-ok}" "$bin" --json "$@"; }
status() { json status; }
brightness() { status | jq -r .brightness; }
fail() { echo "FAIL: $*" >&2; exit 1; }

# 1. Unknown start: no cache, controller present, no state file invented.
out=$(status)
jq -e '.ok == true and .present == true and .brightness == -1' >/dev/null <<<"$out" ||
  fail "unknown start: $out"
[ ! -e "$state_file" ] || fail "status created a state file"

# 2. Commands, restore level, boundary values, permissions.
json off | jq -e '.ok == true and .brightness == 0' >/dev/null
[ "$(cat "$state_file")" = "state=-100" ] || fail "off state: $(cat "$state_file")"
[ "$(stat -c %a "$state_dir")" = 700 ] || fail "state dir mode is not 700"
[ "$(stat -c %a "$state_file")" = 600 ] || fail "state file mode is not 600"
json on | jq -e '.ok == true and .brightness == 100' >/dev/null
json dim 25 | jq -e '.ok == true and .brightness == 25' >/dev/null
json toggle | jq -e '.ok == true and .brightness == 0' >/dev/null
[ "$(cat "$state_file")" = "state=-25" ] || fail "toggle lost restore level"
json toggle | jq -e '.ok == true and .brightness == 25' >/dev/null
json dim 0 | jq -e '.ok == true and .brightness == 0' >/dev/null
[ "$(cat "$state_file")" = "state=-25" ] || fail "dim 0 lost restore level"
json toggle | jq -e '.ok == true and .brightness == 25' >/dev/null
json dim 100 | jq -e '.ok == true and .brightness == 100' >/dev/null

# 3. Invalid commands are rejected before touching state.
before=$(cat "$state_file")
for bad in "dim 101" "dim abc" "dim -1" "off extra" "bogus"; do
  # shellcheck disable=SC2086
  if json $bad >/dev/null 2>&1; then fail "accepted: $bad"; fi
done
[ "$before" = "$(cat "$state_file")" ] || fail "invalid command changed state"

# 4. Corrupt, legacy or oversized state files degrade to unknown.
for bad in $'state=101\n' $'state=25\nextra\n' 'state=25' '' 'garbage' \
           $'state=+25\n' $'state= 25\n' $'state=25 \n' $'state=-\n' \
           $'version=1\nmode=off\nbrightness=0\n' "$(printf 'x%.0s' {1..80})"; do
  printf '%s' "$bad" >"$state_file"
  [ "$(brightness)" = "-1" ] || fail "bad cache was trusted: $bad"
done
printf 'state=30\n' >"$state_file"

# 5. Save failure reports the changed light state but leaves disk alone.
chmod 500 "$state_dir"
set +e
out=$(json dim 70 2>/dev/null)
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "save failure exited zero"
jq -e '.ok == false and .brightness == 70 and
  (.error | contains("could not be saved"))' >/dev/null <<<"$out" ||
  fail "save failure output: $out"
[ "$(cat "$state_file")" = "state=30" ] || fail "disk changed after save failure"
chmod 700 "$state_dir"

# 6. Fail-dark success persists off while keeping the restore level.
printf 'state=30\n' >"$state_file"
out=$(FAKE_USB=dark json dim 70) && fail "failed write exited zero"
jq -e '.ok == false and .present == true and .brightness == 0' >/dev/null <<<"$out" ||
  fail "fail-dark output: $out"
[ "$(cat "$state_file")" = "state=-30" ] || fail "fail-dark state: $(cat "$state_file")"
FAKE_USB=ok json toggle | jq -e '.ok == true and .brightness == 30' >/dev/null ||
  fail "restore level lost after fail-dark"

# 7. Total failure persists unknown, not the old level.
printf 'state=30\n' >"$state_file"
FAKE_USB=unknown json dim 70 >/dev/null 2>&1 && fail "unknown failure exited zero"
[ "$(cat "$state_file")" = "state=0" ] || fail "unknown not persisted"
[ "$(brightness)" = "-1" ] || fail "unknown not reported"

# 8. Missing controller: status is ok + absent; writes fail without a guess.
FAKE_USB=missing json status |
  jq -e '.ok == true and .present == false and .brightness == -1' >/dev/null ||
  fail "missing status"
FAKE_USB=missing json on >/dev/null 2>&1 && fail "missing write exited zero"
[ "$(cat "$state_file")" = "state=0" ] || fail "missing controller changed state"

# 9. Denied controller: present but not writable, cache untouched.
out=$(FAKE_USB=denied json status) && fail "denied status exited zero"
jq -e '.ok == false and .present == true and
  (.error | contains("not writable"))' >/dev/null <<<"$out" ||
  fail "denied status: $out"
FAKE_USB=denied json on >/dev/null 2>&1 && fail "denied write exited zero"
[ "$(cat "$state_file")" = "state=0" ] || fail "denied controller changed state"

# 10. Unsafe state locations are rejected (directory mode, symlinked dir).
bad_home="$work/bad-mode"
mkdir -p "$bad_home/alien-lights"
chmod 755 "$bad_home/alien-lights"
out=$(XDG_STATE_HOME="$bad_home" FAKE_USB=ok "$bin" --json off 2>&1) &&
  fail "world-readable state dir accepted"
jq -e '.ok == false and (.error | contains("cannot lock"))' >/dev/null <<<"$out" ||
  fail "bad dir mode output: $out"
mkdir -p "$work/link-home"
ln -s "$state_dir" "$work/link-home/alien-lights"
out=$(XDG_STATE_HOME="$work/link-home" FAKE_USB=ok "$bin" --json off 2>&1) &&
  fail "symlinked state dir accepted"
jq -e '.ok == false' >/dev/null <<<"$out" || fail "symlink dir output: $out"

# 11. Concurrent toggles serialize on the lock: 8 toggles from off ends off.
printf 'state=-25\n' >"$state_file"
pids=()
for _ in $(seq 1 8); do
  (FAKE_USB=ok "$bin" --json toggle >/dev/null) &
  pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
[ "$(brightness)" = "0" ] || fail "toggles did not serialize"

echo "tests: all checks passed"
