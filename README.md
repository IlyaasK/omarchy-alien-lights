# Alien Lights

A bar widget and small C helper for the Alienware Aurora ACT1250 chassis
lighting controller (AW-ELC, `187c:0550`).

![Alien Lights open on the Omarchy bar](preview.png)

- **Left click** the bulb: off ⇄ the last non-zero level.
- **Right click**: Off / 10% / 25% / 50% / 100%, with any error shown.
- Runs as your desktop user. One udev rule gives access once; every click
  talks straight to USB with no root prompt, Python, or shell command.

## Install

Requirements: Omarchy 4.x, a C compiler, `make`, `pkg-config`, and the
`libusb` headers. Runtime needs `libusb` and udev (both already on Omarchy);
`jq` is only needed for the tests.

With the Omarchy plugin manager:

```sh
omarchy plugin add https://github.com/IlyaasK/omarchy-alien-lights --yes
~/.config/omarchy/plugins/ilyaas.alien-lights/install.sh
```

Or from a clone:

```sh
git clone https://github.com/IlyaasK/omarchy-alien-lights.git
cd omarchy-alien-lights
./install.sh
```

Both paths build the helper to `~/.local/bin/alien-lights-ctl`, install
`/etc/udev/rules.d/60-alienware-aw-elc.rules` (asking for `sudo` once if it
is missing or out of date), and put the widget on the right of the bar. If the
widget still says the controller is missing, log out and back in, or
power-cycle the machine once. To update a clone, run
`git pull && ./install.sh && omarchy restart shell` so the running bar loads
the new QML. If installed with `omarchy plugin add`, run
`omarchy plugin update ilyaas.alien-lights`, then
`~/.config/omarchy/plugins/ilyaas.alien-lights/install.sh`, then
`omarchy restart shell`.

## Remove

```sh
omarchy plugin disable ilyaas.alien-lights
rm -rf ~/.config/omarchy/plugins/ilyaas.alien-lights
rm -f ~/.local/bin/alien-lights-ctl
rm -rf "${XDG_STATE_HOME:-$HOME/.local/state}/alien-lights"
sudo rm -f /etc/udev/rules.d/60-alienware-aw-elc.rules
sudo udevadm control --reload-rules
omarchy restart shell
```

## CLI

```sh
alien-lights-ctl toggle
alien-lights-ctl off
alien-lights-ctl on
alien-lights-ctl dim 25
alien-lights-ctl --json status
```

`status` is read-only and reports the last commanded state, because the
controller has no brightness readback. State lives in one file,
`$XDG_STATE_HOME/alien-lights/state` (normally
`~/.local/state/alien-lights/state`), holding the signed level (`0` unknown,
`1..100` on, `-1..-100` off with the restore level as `abs(value)`) plus the
boot ID and monotonic write budget (`CLOCK_BOOTTIME`). The directory is
`0700`, the file `0600`, replaced atomically (`mkstemp`, `fsync`, `rename`),
and write commands take an exclusive `flock` so concurrent clicks serialize.

## Controller notes

- Writes are three 33-byte dim reports covering the ACT1250's 70 zones
  (28 zones per report), spaced 15 ms as OpenRGB does, each checked against
  the controller's echoed reply. A failed non-zero write tries to turn all
  zones off; if the write or that fallback fails, the cached state becomes
  unknown.
- `status` opens the USB device without claiming the interface, so it does
  not interrupt anything. Measured before the stress test below: status
  3–4 ms; 50 rapid toggles with 0 failures and a 113–127 ms average;
  another series had median 127 ms (range 52–162 ms).
- The controller is rate-sensitive. In testing, a 5 ms delay and about 80
  rapid scripted toggles stopped acknowledging, then failed with timeout/I/O
  errors and the controller disappeared from USB. To keep sustained writes
  far below that threshold across invocations, the helper enforces a
  persisted token bucket before opening USB: a burst of up to 6 writes, then
  at most 1 write every 2 s (30/min), plus a 6 s backoff after any hardware
  write failure. Excess writes fail fast without touching USB; normal bar
  clicks stay well inside the burst.

## Tests

```sh
make test          # no hardware; uses a fake USB backend
make clean && make test SANITIZE="-fsanitize=address,undefined"
```

`tests/state_test.c` exhaustively checks all 201 states × all commands and
levels plus the GCRA rate-limit math, backoff, boot-ID reset, and file-safety
checks. `tests/run.sh` covers the CLI, JSON contract, corrupt/legacy/symlinked
state files, permissions, pre- and post-USB save failures, fail-dark, missing
or denied controller, real-clock cross-invocation rate limiting, and
concurrent toggles. `make` warnings use
`-Wall -Wextra -Wpedantic -Wswitch-enum`.

## Credits and licence

GPL-3.0-or-later. The AW-ELC wire protocol was learned from
[JakeLaney/alien-lights](https://github.com/JakeLaney/alien-lights)
(GPL-3.0-or-later), OpenRGB, and AlienFX-Aurora. The code is a rewrite; the
report format is the same.
