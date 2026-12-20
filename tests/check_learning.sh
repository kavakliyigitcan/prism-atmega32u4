#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
flags=(-std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all)
"${CXX:-c++}" "${flags[@]}" -Isrc -Ihal tests/nn_rollback.cpp src/nn_int4.cpp -o "$tmp/rollback"
"$tmp/rollback"
printf 'INT4 snapshot and rejected-growth replay RNG verified\n'
sed -n '/^void doBench() {$/,/^}$/p' src/main.cpp > "$tmp/bench_from_firmware.h"
"${CXX:-c++}" "${flags[@]}" -I"$tmp" tests/bench_state.cpp src/nn_int4.cpp src/micro_vm.cpp -o "$tmp/bench"
"$tmp/bench"
printf 'Default bench preserves complete live NN state\n'
