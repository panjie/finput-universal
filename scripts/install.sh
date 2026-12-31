#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
build=${1:-build}
[[ -z ${DESTDIR:-} || "$DESTDIR" == /* ]]
cmake --install "$build"
