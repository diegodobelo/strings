#!/usr/bin/env bash
# Builds strings.wasm next to this file. Needs Emscripten (em++) on the PATH.
set -e
cd "$(dirname "$0")"
em++ web.cpp -std=c++17 -O3 -fno-exceptions -fno-rtti -sSTANDALONE_WASM --no-entry \
  -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=33554432 -o strings.wasm
