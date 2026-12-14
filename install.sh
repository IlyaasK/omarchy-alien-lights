#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Install the helper into ~/.local/bin and the widget into the Omarchy
# plugin directory. The udev rule is separate because it needs root.
set -euo pipefail

repo_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
bin_dir=${XDG_BIN_HOME:-"$HOME/.local/bin"}
plugin_id=ilyaas.alien-lights
plugin_dir="$HOME/.config/omarchy/plugins/$plugin_id"

command -v cc >/dev/null || { echo "a C compiler is required (cc)" >&2; exit 1; }
command -v pkg-config >/dev/null || { echo "pkg-config is required" >&2; exit 1; }
pkg-config --exists libusb-1.0 || {
  echo "libusb headers are required; on Omarchy: sudo pacman -S libusb" >&2
  exit 1
}

make -C "$repo_dir"

install -d "$bin_dir"
install -m 0755 "$repo_dir/build/alien-lights-ctl" "$bin_dir/alien-lights-ctl"

# Replace only this plugin's directory, never the whole plugins tree.
rm -rf "$plugin_dir"
install -d "$plugin_dir"
install -m 0644 "$repo_dir/manifest.json" "$plugin_dir/manifest.json"
install -m 0644 "$repo_dir/BarWidget.qml" "$plugin_dir/BarWidget.qml"
install -m 0644 "$repo_dir/LICENSE" "$plugin_dir/LICENSE"
install -m 0644 "$repo_dir/README.md" "$plugin_dir/README.md"
install -d "$plugin_dir/i18n"
install -m 0644 "$repo_dir/i18n/en.json" "$plugin_dir/i18n/en.json"

if command -v omarchy >/dev/null; then
  omarchy-shell shell rescanPlugins >/dev/null 2>&1 || true
  omarchy plugin enable "$plugin_id" >/dev/null 2>&1 || true
  omarchy bar put "$plugin_id" --section right >/dev/null 2>&1 || true
fi

echo "Installed the helper to $bin_dir/alien-lights-ctl"
echo "Installed the widget to $plugin_dir"

if [ ! -e /etc/udev/rules.d/60-alienware-aw-elc.rules ]; then
  echo
  echo "One more step is needed for USB access:"
  echo "  sudo $repo_dir/install-udev.sh"
fi
