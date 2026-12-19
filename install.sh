#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and install the helper, the widget, and (once, with sudo) the udev rule.
set -euo pipefail

repo_dir=$(unset CDPATH; cd -- "$(dirname -- "$0")" && pwd)
bin_dir=${XDG_BIN_HOME:-"$HOME/.local/bin"}
plugin_id=ilyaas.alien-lights
plugin_dir="$HOME/.config/omarchy/plugins/$plugin_id"
rule_file=/etc/udev/rules.d/60-alienware-aw-elc.rules
rule_content='# Permit the active desktop user to open the Alienware AW-ELC controller.
# GROUP is deliberately unset: Arch and Omarchy have no plugdev group, and a
# missing group would make udev skip the rule, including the uaccess tag.
SUBSYSTEM=="usb", ATTR{idVendor}=="187c", ATTR{idProduct}=="0550", MODE="0660", TAG+="uaccess"'

command -v cc >/dev/null || { echo "a C compiler is required (cc)" >&2; exit 1; }
command -v pkg-config >/dev/null || { echo "pkg-config is required" >&2; exit 1; }
pkg-config --exists libusb-1.0 || {
  echo "libusb headers are required; on Omarchy: sudo pacman -S libusb" >&2
  exit 1
}

make -C "$repo_dir"

install -d "$bin_dir"
install -m 0755 "$repo_dir/build/alien-lights-ctl" "$bin_dir/alien-lights-ctl"

if [[ $(realpath -m -- "$repo_dir") != $(realpath -m -- "$plugin_dir") ]]; then
  # Replace only this plugin's directory, never the whole plugins tree.
  rm -rf "$plugin_dir"
  install -d "$plugin_dir/i18n"
  install -m 0644 "$repo_dir/manifest.json" "$plugin_dir/manifest.json"
  install -m 0644 "$repo_dir/BarWidget.qml" "$plugin_dir/BarWidget.qml"
  install -m 0644 "$repo_dir/LICENSE" "$plugin_dir/LICENSE"
  install -m 0644 "$repo_dir/i18n/en.json" "$plugin_dir/i18n/en.json"
fi

as_root() {
  if [[ $(id -u) -eq 0 ]]; then "$@"; else sudo "$@"; fi
}

if [[ ! -f $rule_file ]] || [[ "$(cat "$rule_file" 2>/dev/null || true)" != "$rule_content" ]]; then
  if [[ $(id -u) -ne 0 ]] && ! command -v sudo >/dev/null; then
    echo "sudo is needed once to install the udev rule." >&2
    exit 1
  fi
  tmp=$(mktemp)
  trap 'rm -f "$tmp"' EXIT
  printf '%s\n' "$rule_content" >"$tmp"
  echo "Installing the AW-ELC udev rule (sudo once)..."
  as_root install -m 0644 "$tmp" "$rule_file"
  as_root udevadm control --reload-rules
  as_root udevadm trigger --action=change --subsystem-match=usb \
    --attr-match=idVendor=187c --attr-match=idProduct=0550
  rm -f "$tmp"
  trap - EXIT
fi

if command -v omarchy >/dev/null; then
  omarchy-shell shell rescanPlugins >/dev/null 2>&1 || true
  omarchy plugin enable "$plugin_id" >/dev/null 2>&1 || true
  omarchy bar put "$plugin_id" --section right >/dev/null 2>&1 || true
fi

echo "Installed the helper to $bin_dir/alien-lights-ctl"
echo "Installed the widget to $plugin_dir"
echo "If the controller stays unavailable, power-cycle the machine once."
