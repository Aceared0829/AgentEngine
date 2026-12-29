#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd -- "$repo_root"

require_command() {
    local tool="$1"

    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'Error: required tool "%s" was not found in PATH.\n' "$tool" >&2
        exit 1
    fi
}

for tool in cmake ninja dotnet clang; do
    require_command "$tool"
done

run_preset() {
    local preset="$1"

    printf '\n==> Configuring %s preset\n' "$preset"
    cmake --preset "$preset"

    printf '\n==> Building %s preset\n' "$preset"
    cmake --build --preset "$preset"

    printf '\n==> Testing %s preset\n' "$preset"
    ctest --preset "$preset" --output-on-failure
}

run_preset debug
run_preset release

printf '\nAll debug and release checks passed.\n'
