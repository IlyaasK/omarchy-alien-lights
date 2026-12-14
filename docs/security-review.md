# Security review

Scope: the C helper (`src/`), the QML widget (`BarWidget.qml`), the udev
rule, and the install/CI scripts. Reviewed 2026-12-14.

## Threat model

| Asset | Trust boundary | Attacker |
|-------|----------------|----------|
| Chassis lighting control | QML → helper (`Process` argv, JSON stdout) | anything that can print to the helper's stdout |
| State cache (`~/.local/state/alien-lights/state`) | helper → filesystem | the local user, a corrupted cache |
| USB device | helper → libusb | a device claiming `187c:0550` |
| Shell process | plugin runs unsandboxed inside `omarchy-shell` | any text the plugin renders |

The plugin is not privileged. The only privilege escalation is the one-time
udev install; the rule itself grants the active seat user access to one
USB ID with `TAG+="uaccess"`.

## Controls

- **No shell.** The widget sets `Process.command` as an argv array. The
  helper never calls `system`, `popen` or a shell; arguments are parsed
  with `strtol` against explicit ranges.
- **Fixed output contract.** One JSON object, all fields validated in QML.
  Error text is truncated to 180 characters and rendered with
  `Text.PlainText` (no rich-text or resource loading).
- **State files.** Directory 0700 and checked with `lstat` (not a symlink,
  owned by the caller), file 0600, `O_NOFOLLOW`, `mkstemp` + `fsync` +
  `rename`, one `flock` per command.
- **Protocol bounds.** 33-byte reports, at most 28 segments per packet,
  zone count 1..255, report preamble validated, acknowledgement timeout
  capped, fail-dark on a partial write.
- **Privilege scope.** The udev rule matches only `187c:0550` and uses
  `uaccess`; no setuid binary, no daemon, no root call at runtime.
- **Supply chain.** CI actions are pinned to full commit SHAs; no runtime
  downloads outside the optional TLA+ tool used by developers/CI.

## Scans

| Tool | Result |
|------|--------|
| Semgrep (`--config auto`, 92 rules) | 0 findings after pinning CI actions |
| deepsec `scan` (free regex pass, 74 matchers) | 1 candidate: `.github/workflows/ci.yml` (path-based "workflow file" candidate); manually cleared, actions pinned |
| deepsec AI `process` | not run — no model API key/Vercel token on this machine |
| Manual review | no exploitable issue found; residuals below |

The deepsec candidate is not a finding by itself: its matcher fires on any
GitHub workflow file. The inspected workflow has read-only `permissions`,
pinned actions, no secrets and no write token.

## Residual risks

1. **Device spoofing.** Any USB device with VID/PID `187c:0550` that
   presents interface 0 can be opened. A malicious device could receive
   the lighting reports or return malformed data. Responses are bounded
   and validated; the impact is limited to lighting behaviour and a
   denial of service. This is the same trust model as OpenRGB/hidapi.
2. **Same-user state tampering.** A process running as the same user can
   edit the cache and make the UI report a stale level. That is not a
   privilege boundary; the helper still validates ranges and never
   executes state-file content.
3. **Unclean shutdown between USB write and cache write.** The controller
   can be at the new level while the disk cache is old; the helper flags
   `persisted: false` on a save failure, and TLC proves the divergence is
   never silent. A hard power loss can still leave a stale cache; the next
   command is authoritative.
4. **Score of the physical ring.** The helper writes all reported
   segments; it does not verify the optical result. Hardware faults are
   out of scope for the formal model.
5. **Plugin trust.** All Omarchy plugins run unsandboxed. This repo is
   small (one QML file, one C helper) and is meant to be reviewed before
   enabling; `omarchy plugin add` warns about this too.

## Reproduce

```sh
uvx semgrep --config auto --error --text --exclude build --exclude .git .
cd .deepsec && npx deepsec scan
make test && make tla
```
