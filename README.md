# Alien Lights for Omarchy

A bar widget for the LED ring and chassis lighting on the Alienware Aurora
ACT1250, plus a small C helper that talks to the Dell/Alienware **AW-ELC**
lighting controller (`187c:0550`) without Alienware Command Center.

- **Left click** the lightbulb: off ⇄ back to the last non-zero level.
- **Right click**: a card with Off / 10% / 25% / 50% / 100% and any error.
- No Python at runtime, no shell interpolation, no root prompt per click.
- An explicit state machine and a TLA+ model of it.


## Install

Requirements: Omarchy 4.x, a C compiler, `pkg-config`, `libusb` headers,
`jq` only for the test suite.

```sh
git clone https://github.com/IlyaasK/omarchy-alien-lights.git
cd omarchy-alien-lights
./install.sh          # helper -> ~/.local/bin, widget -> ~/.config/omarchy/plugins
sudo ./install-udev.sh
```

The udev rule grants the active desktop user access to the controller
(`TAG+="uaccess"`). If the widget still says the controller is not
writable, unplug/replug the controller or log out and back in.

Put it on the bar explicitly if `install.sh` did not:

```sh
omarchy bar put ilyaas.alien-lights --section right
```

## CLI

```sh
alien-lights-ctl off            # all segments to zero
alien-lights-ctl on             # 100%
alien-lights-ctl dim 25
alien-lights-ctl toggle
alien-lights-ctl status --json
```

`status` never invents a brightness: the controller has no readback, so it
reports the persisted last commanded state. `--simulate` exercises the
state machine without USB (used by the tests).

State lives in `$XDG_STATE_HOME/alien-lights/state` (usually
`~/.local/state/alien-lights/state`), mode 0600, written atomically.

## Performance, measured

The reference Python CLI starts in **38 ms** before it touches USB and then
sleeps a fixed **70 ms** after every controller report. This helper starts
in **0.44 ms** (50 runs, `--simulate status`) and polls for the
acknowledgement instead of sleeping a fixed delay, so a real command is one
report plus a few milliseconds of polling.

| Path                              | Measured / expected |
|-----------------------------------|---------------------|
| Python `--version` (startup only) | 38 ms               |
| C helper `--simulate status`      | 0.44 ms             |
| C helper real command             | ~15–30 ms (USB ack) |

**On the "assembly" ask:** this is C, not assembly. The latency is a USB
control transfer and the controller's own response time; hand-written
assembly cannot beat the kernel's USB stack here, and would grow the
codebase instead of halving it. The honest wins are the ones above:
process startup, no fixed sleeps and a cached segment count. There is no
credible 1000x to claim, and the numbers are reproducible with the test
suite.

## State machine

The controller state is `unknown | off | dim(p) | on`, with `unknown` and
`off` restoring `last_nonzero` on toggle. The process pipeline is
`idle → pending → applied → idle`, with explicit `ApplyFail` and
`SaveFail` edges. The cache is only updated after the controller
acknowledges a write. See [docs/state-machines.md](docs/state-machines.md)
for the tables and Mermaid diagrams.

## Formal model

[`spec/AlienLights.tla`](spec/AlienLights.tla) models command begin, USB
apply success/failure, fail-dark, persistence success/failure, restart and
read-only refresh. TLC checks:

- `CacheIsLastApplied` — the cache only moves after an acknowledged write.
- `TrustedHardwareMatchesCache` — an idle, error-free cache matches hardware.
- `DiskMatchesCache` — disk/cache divergence is never silent.
- `NoPendingWithoutCommand`, `ToggleFromOff`, `ToggleFromOn`.

```sh
./spec/run-tlc.sh
```

Current result: **79,986 states generated, 9,918 distinct, no error**, depth
12 (TLC 2.19, `Brightnesses = {0,10,25,50,100}`, `MaxZones = 8`). The model
abstracts the 70-segment count to a smaller bound; segment count is checked
for range, not lighting behaviour.

This is a verified design, not a verified binary. The C implementation is
kept line-by-line close to the model, and the simulate tests cover the
same transitions, but no C-level proof (e.g. Frama-C/refinement) is claimed.

## Security

- No shell is involved anywhere: the widget runs fixed argv arrays, the
  helper validates every number and mode, and QML displays all helper text
  as `Text.PlainText`.
- State file: 0600, atomically replaced, state directory 0700 and checked
  for symlinks/foreign ownership, `flock` serialises commands.
- The udev rule is scoped to vendor/product `187c:0550` and uses `uaccess`.
- See [docs/security-review.md](docs/security-review.md) for the threat
  model and the scan results.

## Development

```sh
make            # build
make test       # state machine + concurrency tests, no hardware
make tla        # download tla2tools.jar and run TLC
./install.sh    # local install
```

## Credits and licence

GPL-3.0-or-later. The AW-ELC protocol was learned from
[JakeLaney/alien-lights](https://github.com/JakeLaney/alien-lights) (also
GPL-3.0-or-later), OpenRGB's Alienware controller, and AlienFX-Aurora.
The C transport and state machine are a rewrite, not a copy; the wire
format is the same.
