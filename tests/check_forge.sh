#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
ref=c25ae32a7d0e7099959d8ec1e8048985f03d3c53
git show "$ref:src/micro_vm.cpp" |
  sed -e 's#"../hal/runtime.h"#"runtime.h"#' \
      -e 's/\bvmForge\b/vmForgeReference/g' \
      -e 's/\bvmMods\b/vmModsReference/g' \
      -e 's/\bvmExec\b/vmExecReference/g' \
      -e 's/\bvmValidate\b/vmValidateReference/g' \
      -e 's/\bvmInstall\b/vmInstallReference/g' \
      -e 's/\bvmClearMods\b/vmClearModsReference/g' > "$tmp/reference-body.cpp"
{ printf '#include "micro_vm.h"\nVmResult vmExecReference(const uint8_t*,uint8_t,int16_t,int16_t);\n'; cat "$tmp/reference-body.cpp"; } > "$tmp/reference.cpp"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -fsanitize=undefined \
  -fno-sanitize-recover=undefined -Isrc -Ihal tests/forge_equivalence.cpp \
  src/micro_vm.cpp "$tmp/reference.cpp" -o "$tmp/forge"
"$tmp/forge"
