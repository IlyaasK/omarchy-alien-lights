#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
jar=${TLA2TOOLS_JAR:-"$here/tla2tools.jar"}

if [ ! -f "$jar" ]; then
  echo "downloading tla2tools.jar..."
  curl -fsSL -o "$jar" \
    https://github.com/tlaplus/tlaplus/releases/latest/download/tla2tools.jar
fi

exec java -cp "$jar" tlc2.TLC -workers auto -config "$here/AlienLights.cfg" \
  "$here/AlienLights.tla"
