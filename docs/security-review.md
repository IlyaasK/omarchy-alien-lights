# Security review

Scope: `src/`, `BarWidget.qml`, `install.sh`, and `.github/workflows/ci.yml`.
Reviewed 2026-12-18.

## Threat model

| Asset | Trust boundary | Attacker |
|-------|----------------|----------|
| Chassis lighting | QML → helper (argv in, JSON out) | anything that can write helper stdout |
| State cache (`~/.local/state/alien-lights/state`) | helper → filesystem | same user, corrupted file |
| USB device | helper → libusb | a device claiming `187c:0550` |
| Shell process | plugin runs unsandboxed in `omarchy-shell` | any text the widget renders |

The plugin is not privileged. The only privileged action is the one-time
udev rule install; the rule grants the active seat user access to one USB ID
with `TAG+="uaccess"` and no setuid helper or daemon exists.

## Controls

- **No shell.** QML sets `Process.command` as an argv array; the helper never
  calls `system`, `popen`, or a shell. Numbers are parsed with `strtol` and
  explicit `0..100` range checks.
- **Fixed output contract.** One JSON object; QML validates `ok` and `present`
  booleans and an integer `brightness` in `-1..100`. Error text is truncated
  to 180 characters and rendered as `Text.PlainText`, so it cannot load rich
  text or resources.
- **State files.** Directory must be owned by the caller with no group/other
  permission (`0700`); file is opened with `O_NOFOLLOW`, must be a regular
  file under 32 bytes, and must match `state=<signed int>\n` in `-100..100`.
  Writes use `mkstemp` + `fchmod 0600` + `fsync` + `rename` while holding one
  `flock` on the state directory.
- **Protocol bounds.** Fixed 33-byte reports, at most 28 zones per report,
  fixed 70-zone count, exact echoed prefix checked, 1 s bounded ack wait,
  unknown command state never trusted, fail-dark on a partial write.
- **Privilege scope.** The udev rule matches only `187c:0550` with `uaccess`.
  `install.sh` invokes `sudo` only for the rule file and udev reload/trigger.
- **Supply chain.** CI actions are pinned to full commit SHAs, workflow
  permissions are read-only, and there are no runtime downloads.

## Scans

| Tool | Result |
|------|--------|
| Semgrep (`--config auto`, 92 rules) | 0 findings across 15 repo files plus the 3 test files, which were scanned from a copy because Semgrep ignores `tests/` by default (2026-12-18) |
| deepsec `scan` (free regex pass, 74 matchers) | 1 candidate in `.github/workflows/ci.yml` from the path-only `github-workflow-security` matcher; manually cleared |
| deepsec AI `process` | not run — no model API key / Vercel token on this machine |
| `clang --analyze` | 0 diagnostics on `src/state.c`, `src/awelc.c`, `src/main.c` (2026-12-18) |
| `clang-tidy` (bugprone, clang-analyzer, performance, portability) | 2 low-risk warnings, both `bugprone-easily-swappable-parameters`: `state_target` and `emit_result`; all call sites reviewed |
| ASan + UBSan | 123,818 state assertions and all CLI/failure/concurrency tests pass |
| ShellCheck + `bash -n` | 0 findings on `install.sh` and `tests/run.sh` |

The deepsec candidate is not a finding by itself: its matcher fires on any
GitHub workflow file. The inspected workflow has read-only `permissions`, one
SHA-pinned action, no secrets, and no write token.

## Residual risks

1. **Device spoofing.** Any USB device with VID/PID `187c:0550` and interface
   0 can be opened. A malicious device could read reports or return malformed
   replies. Parsing is bounded and only affects lighting or denial of service;
   the same trust model applies to OpenRGB/hidapi.
2. **Same-user state tampering.** A same-user process can edit the cache and
   make the UI show a stale level. This is not a privilege boundary; the
   helper validates ranges and never executes file content.
3. **Power loss between USB write and cache write.** A hard crash can leave
   hardware at a new level while the cache is old. A normal save failure is
   reported as `ok:false` with a nonzero exit; the next command is
   authoritative. There is no readback from the controller.
4. **Physical lighting.** The helper validates controller echoes, not the
   optical result. Hardware or firmware faults are outside the helper's
   control; during testing on 2026-12-18 about 80 rapid 5 ms-spaced toggles
   made the controller stop acknowledging, then fail with timeout/I/O and
   disappear from USB. Post-crash hardware behaviour is not yet verified and
   needs a physical power cycle.
5. **Plugin trust.** Omarchy plugins run unsandboxed. This repo is small (one
   QML file and one C helper) and meant to be reviewed before enabling;
   `omarchy plugin add` warns about this too.

## Reproduce

```sh
make check
make clean && make test SANITIZE="-fsanitize=address,undefined -fno-omit-frame-pointer"
omarchy plugin validate .
clang --analyze -std=c11 -D_GNU_SOURCE $(pkg-config --cflags libusb-1.0) \
  src/state.c src/awelc.c src/main.c
uvx semgrep --config auto --error --text --no-git-ignore --exclude build --exclude .git .
# Copy tests/ outside a directory named tests/ to scan those too.
# deepsec scan needs a local workspace whose project root is this repo:
cd .deepsec && npx deepsec scan
```
