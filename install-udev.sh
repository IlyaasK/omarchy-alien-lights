#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Install the AW-ELC udev rule. Run as root or let this script ask sudo.
set -euo pipefail

repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

if [ "$(id -u)" -ne 0 ]; then
  exec sudo -- "$0" "$@"
fi

install -m 0644 "$repo_dir/udev/60-alienware-aw-elc.rules" \
  /etc/udev/rules.d/60-alienware-aw-elc.rules
udevadm control --reload-rules
udevadm trigger --action=change --subsystem-match=usb \
  --attr-match=idVendor=187c --attr-match=idProduct=0550

echo "Installed the AW-ELC udev rule. If access is still denied, unplug and"
echo "replug the machine's USB lighting controller (or reboot)."
