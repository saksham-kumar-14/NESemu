#!/usr/bin/env bash
set -euo pipefail

WEB="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(dirname "$WEB")"
OUT="${1:-$WEB/dist}"

mkdir -p "$OUT"

em++ -std=c++17 -O3 \
    -I"$ROOT/src" \
    "$ROOT/src/bus.cpp" "$ROOT/src/cartridge.cpp" "$ROOT/src/cpu.cpp" "$ROOT/src/ppu.cpp" \
    "$WEB/nes_web.cpp" \
    -o "$OUT/nes.js" \
    -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createNES \
    -sENVIRONMENT=web,node \
    -sALLOW_MEMORY_GROWTH=1 \
    -sEXPORTED_FUNCTIONS=_malloc,_free \
    -sEXPORTED_RUNTIME_METHODS=HEAPU8

cp "$WEB"/public/* "$OUT"/
cp "$ROOT/nestest.nes" "$OUT"/

echo "Built $OUT ($(du -sh "$OUT" | cut -f1))"
