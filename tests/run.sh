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
export FAKE_USB_LOG="$work/usb.log"
case_n=0

fresh() {
  case_n=$((case_n + 1))
  export XDG_STATE_HOME="$work/case-$case_n"
  state_dir="$XDG_STATE_HOME/alien-lights"
  state_file="$state_dir/state"
  : >"$FAKE_USB_LOG"
}
usb_writes() { wc -l <"$FAKE_USB_LOG" | tr -d ' '; }
state_val() { sed -n '1s/^state=//p' "$state_file"; }
write_state() {
  mkdir -p "$state_dir"
  chmod 700 "$state_dir"
  printf 'state=%s\nboot=%s\ntat_ms=0\n' "$1" "$boot_id" >"$state_file"
  chmod 600 "$state_file"
}
json() { FAKE_USB="${FAKE_USB:-ok}" "$bin" --json "$@"; }
status() { json status; }
brightness() { status | jq -r .brightness; }
fail() { echo "FAIL: $*" >&2; exit 1; }

boot_id=$(tr -d '\n' </proc/sys/kernel/random/boot_id 2>/dev/null || echo none)

# 1. Unknown start: no cache, controller present, no state file invented.
fresh
out=$(status)
jq -e '.ok == true and .present == true and .brightness == -1' >/dev/null <<<"$out" ||
  fail "unknown start: $out"
[ ! -e "$state_file" ] || fail "status created a state file"
[ "$(usb_writes)" = "0" ] || fail "status performed a USB write"

# 2. Commands, restore level, boundary values, permissions.
fresh
json off | jq -e '.ok == true and .brightness == 0' >/dev/null
[ "$(state_val)" = "-100" ] || fail "off state: $(cat "$state_file")"
[ "$(stat -c %a "$state_dir")" = 700 ] || fail "state dir mode is not 700"
[ "$(stat -c %a "$state_file")" = 600 ] || fail "state file mode is not 600"
json on | jq -e '.ok == true and .brightness == 100' >/dev/null
json dim 25 | jq -e '.ok == true and .brightness == 25' >/dev/null
json toggle | jq -e '.ok == true and .brightness == 0' >/dev/null
[ "$(state_val)" = "-25" ] || fail "toggle lost restore level"
json toggle | jq -e '.ok == true and .brightness == 25' >/dev/null
json dim 0 | jq -e '.ok == true and .brightness == 0' >/dev/null
[ "$(state_val)" = "-25" ] || fail "dim 0 lost restore level"

fresh
write_state -25
json toggle | jq -e '.ok == true and .brightness == 25' >/dev/null
json dim 100 | jq -e '.ok == true and .brightness == 100' >/dev/null

# 3. Invalid commands are rejected before touching state or USB.
before=$(cat "$state_file")
: >"$FAKE_USB_LOG"
for bad in "dim 101" "dim abc" "dim -1" "off extra" "bogus"; do
  # shellcheck disable=SC2086
  if json $bad >/dev/null 2>&1; then fail "accepted: $bad"; fi
done
[ "$before" = "$(cat "$state_file")" ] || fail "invalid command changed state"
[ "$(usb_writes)" = "0" ] || fail "invalid command touched USB"

# 4. Corrupt, legacy or oversized state files degrade to unknown on status,
#    and fail closed without touching USB on write commands.
fresh
mkdir -p "$state_dir" && chmod 700 "$state_dir"
for bad in $'state=101\nboot=x\ntat_ms=0\n' $'state=25\n' 'state=25' '' 'garbage' \
           $'state=+25\nboot=x\ntat_ms=0\n' $'state=25\nboot=x\ntat_ms=-1\n' \
           $'version=1\nmode=off\nbrightness=0\n' "$(printf 'x%.0s' {1..160})"; do
  printf '%s' "$bad" >"$state_file"
  chmod 600 "$state_file"
  [ "$(brightness)" = "-1" ] || fail "bad cache was trusted: $bad"
done
printf 'garbage\n' >"$state_file" && chmod 600 "$state_file"
out=$(json dim 50) && fail "corrupt state write exited zero"
jq -e '.ok == false and (.error | contains("state reset"))' >/dev/null <<<"$out" ||
  fail "corrupt write output: $out"
[ "$(usb_writes)" = "0" ] || fail "corrupt state write touched USB"

# 5a. Unwritable state dir fails closed before touching USB.
fresh
write_state 30
chmod 500 "$state_dir"
set +e
out=$(json dim 70 2>/dev/null)
rc=$?
set -e
[ "$rc" -ne 0 ] || fail "unwritable state dir exited zero"
jq -e '.ok == false and .brightness == 30 and
  (.error | contains("cannot save state"))' >/dev/null <<<"$out" ||
  fail "unwritable state dir output: $out"
[ "$(usb_writes)" = "0" ] || fail "unwritable state dir touched USB"
[ "$(state_val)" = "30" ] || fail "disk changed on unwritable dir"
chmod 700 "$state_dir"

# 5b. Save failure after USB write reports achieved level and error.
fresh
write_state 30
set +e
out=$(FAKE_USB_FREEZE_DIR="$state_dir" json dim 70 2>/dev/null)
rc=$?
set -e
chmod 700 "$state_dir"
[ "$rc" -ne 0 ] || fail "post-USB save failure exited zero"
jq -e '.ok == false and .brightness == 70 and
  (.error | contains("could not be saved"))' >/dev/null <<<"$out" ||
  fail "post-USB save failure output: $out"
[ "$(usb_writes)" = "1" ] || fail "post-USB save failure did not reach USB"
[ "$(state_val)" = "30" ] || fail "disk changed after post-USB save failure"

# 6. Fail-dark persists off, keeps restore level, and enforces backoff.
fresh
write_state 30
out=$(FAKE_USB=dark json dim 70) && fail "failed write exited zero"
jq -e '.ok == false and .present == true and .brightness == 0' >/dev/null <<<"$out" ||
  fail "fail-dark output: $out"
[ "$(state_val)" = "-30" ] || fail "fail-dark state: $(cat "$state_file")"
[ "$(usb_writes)" = "1" ] || fail "fail-dark expected 1 USB attempt"
out=$(FAKE_USB=ok json toggle) && fail "immediate retry after fail-dark exited zero"
jq -e '.ok == false and .brightness == 0 and
  (.error | contains("rate limit"))' >/dev/null <<<"$out" ||
  fail "fail-dark backoff output: $out"
[ "$(usb_writes)" = "1" ] || fail "backoff did not block USB write"
# Simulate reboot to confirm restore level survived fail-dark cleanly.
printf 'state=-30\nboot=earlier-boot\ntat_ms=999999999999\n' >"$state_file"
FAKE_USB=ok json toggle | jq -e '.ok == true and .brightness == 30' >/dev/null ||
  fail "restore level lost after fail-dark"

# 7. Total failure persists unknown and enforces backoff.
fresh
write_state 30
FAKE_USB=unknown json dim 70 >/dev/null 2>&1 && fail "unknown failure exited zero"
[ "$(state_val)" = "0" ] || fail "unknown not persisted"
[ "$(brightness)" = "-1" ] || fail "unknown not reported"
FAKE_USB=ok json on >/dev/null 2>&1 && fail "immediate retry after unknown exited zero"
[ "$(usb_writes)" = "1" ] || fail "unknown backoff did not block USB write"

# 8. Missing controller: status is ok + absent; writes fail without a guess.
fresh
write_state 0
FAKE_USB=missing json status |
  jq -e '.ok == true and .present == false and .brightness == -1' >/dev/null ||
  fail "missing status"
FAKE_USB=missing json on >/dev/null 2>&1 && fail "missing write exited zero"
[ "$(state_val)" = "0" ] || fail "missing controller changed state"

# 9. Denied controller: present but not writable, cache untouched.
fresh
write_state 0
out=$(FAKE_USB=denied json status) && fail "denied status exited zero"
jq -e '.ok == false and .present == true and
  (.error | contains("not writable"))' >/dev/null <<<"$out" ||
  fail "denied status: $out"
FAKE_USB=denied json on >/dev/null 2>&1 && fail "denied write exited zero"
[ "$(state_val)" = "0" ] || fail "denied controller changed state"

# 10. Unsafe state locations are rejected (dir mode, symlinked dir/file).
bad_home="$work/bad-mode"
mkdir -p "$bad_home/alien-lights"
chmod 755 "$bad_home/alien-lights"
out=$(XDG_STATE_HOME="$bad_home" FAKE_USB=ok "$bin" --json off 2>&1) &&
  fail "world-readable state dir accepted"
jq -e '.ok == false and (.error | contains("cannot lock"))' >/dev/null <<<"$out" ||
  fail "bad dir mode output: $out"

fresh
mkdir -p "$work/link-home"
mkdir -p "$state_dir" && chmod 700 "$state_dir"
ln -s "$state_dir" "$work/link-home/alien-lights"
out=$(XDG_STATE_HOME="$work/link-home" FAKE_USB=ok "$bin" --json off 2>&1) &&
  fail "symlinked state dir accepted"
jq -e '.ok == false' >/dev/null <<<"$out" || fail "symlink dir output: $out"

fresh
mkdir -p "$state_dir" && chmod 700 "$state_dir"
printf 'state=10\nboot=%s\ntat_ms=0\n' "$boot_id" >"$work/outside-state"
chmod 600 "$work/outside-state"
ln -s "$work/outside-state" "$state_file"
out=$(json dim 20) && fail "symlinked state file accepted"
jq -e '.ok == false and (.error | contains("cannot read state"))' >/dev/null <<<"$out" ||
  fail "symlinked state file output: $out"
[ "$(usb_writes)" = "0" ] || fail "symlinked state file touched USB"

# 11. Concurrent toggles serialize on flock and obey burst cap (6 of 8).
fresh
write_state -25
conc_dir="$work/concurrent"
mkdir -p "$conc_dir"
pids=()
for i in $(seq 1 8); do
  (
    set +e
    out=$(FAKE_USB=ok "$bin" --json toggle)
    rc=$?
    printf '%d %s\n' "$rc" "$out" >"$conc_dir/$i"
  ) &
  pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
ok_count=0
limited_count=0
for i in $(seq 1 8); do
  read -r rc out <"$conc_dir/$i"
  if [ "$rc" -eq 0 ]; then
    ok_count=$((ok_count + 1))
  else
    jq -e '.ok == false and (.error | contains("rate limit"))' >/dev/null <<<"$out" ||
      fail "unexpected concurrent failure: $out"
    limited_count=$((limited_count + 1))
  fi
done
[ "$ok_count" -eq 6 ] || fail "expected 6 concurrent successes, got $ok_count"
[ "$limited_count" -eq 2 ] || fail "expected 2 rate-limited, got $limited_count"
[ "$(usb_writes)" = "6" ] || fail "expected 6 USB writes, got $(usb_writes)"
[ "$(brightness)" = "0" ] || fail "6 serialized toggles from off did not end off"

# 12. Real-clock sustained rate limit across invocations and 2 s refill.
fresh
for i in $(seq 1 6); do
  json dim "$((i * 10))" | jq -e ".ok == true and .brightness == $((i * 10))" >/dev/null ||
    fail "burst write $i failed"
done
for _ in $(seq 1 10); do
  out=$(json dim 99) && fail "excess rapid write exited zero"
  jq -e '.ok == false and .present == true and .brightness == 60 and
    (.error | contains("rate limit exceeded"))' >/dev/null <<<"$out" ||
    fail "rate limit output: $out"
done
[ "$(usb_writes)" = "6" ] || fail "rate-limited writes touched USB"
[ "$(state_val)" = "60" ] || fail "rate-limited writes changed state"

sleep 2.1
json dim 80 | jq -e '.ok == true and .brightness == 80' >/dev/null ||
  fail "write rejected after 2 s refill"
[ "$(usb_writes)" = "7" ] || fail "refilled write did not reach USB"
json dim 90 >/dev/null 2>&1 && fail "second write allowed immediately after 1-token refill"
[ "$(usb_writes)" = "7" ] || fail "extra post-refill write touched USB"

echo "tests: all checks passed"
