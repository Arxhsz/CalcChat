#!/usr/bin/env bash
# Builds se-headless (TI-84 Plus SE emulator for tests) from TilEm's core
# in ~/CE-UART/tilem (git clone https://github.com/debrouxl/tilem). TilEm is
# GPL; it is compiled here, not copied into this repository.
set -euo pipefail
TILEM="${TILEM:-$HOME/CE-UART/tilem}"
OUT="${1:-$HOME/CE-UART/tilem/se-headless}"
HERE="$(cd "$(dirname "$0")" && pwd)"
CFG="$(mktemp -d)"
printf '#define PACKAGE "tilem"\n#define PACKAGE_VERSION "2.0"\n' > "$CFG/config.h"
SRC=("$TILEM"/emu/*.c "$TILEM"/emu/x*/*.c)
cc -O2 -w -DHAVE_CONFIG_H -DPACKAGE_VERSION=\"2.0\" -I"$CFG" -I"$TILEM/emu" -o "$OUT" "$HERE/se_headless.c" "${SRC[@]}"
rm -rf "$CFG"
echo "built $OUT"
