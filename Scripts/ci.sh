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

printf '\n==> Running C# generator tests\n'
dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo

run_preset() {
    local preset="$1"
    local -a ts_config=()
    local -a quickjs_config=()

    if [[ -n "${AGENT_NODE_INCLUDE_DIR:-}" ]]; then
        require_command node
        ts_config+=("-DAGENT_NODE_INCLUDE_DIR=${AGENT_NODE_INCLUDE_DIR}")
    fi
    if [[ -n "${AGENT_TSC_EXECUTABLE:-}" ]]; then
        if [[ ! -f "${AGENT_TSC_EXECUTABLE}" ]]; then
            printf 'Error: AGENT_TSC_EXECUTABLE does not exist: %s\n' "${AGENT_TSC_EXECUTABLE}" >&2
            exit 1
        fi
        ts_config+=("-DAGENT_TSC_EXECUTABLE=${AGENT_TSC_EXECUTABLE}")
    fi
    case "${AGENT_ENABLE_QUICKJS:-}" in
        1|ON|on|TRUE|true|YES|yes)
            quickjs_config+=("-DAGENT_ENABLE_QUICKJS=ON")
            ;;
    esac
    if [[ -n "${AGENT_QUICKJS_SOURCE_DIR:-}" ]]; then
        quickjs_config+=("-DAGENT_ENABLE_QUICKJS=ON")
        quickjs_config+=("-DAGENT_QUICKJS_SOURCE_DIR=${AGENT_QUICKJS_SOURCE_DIR}")
    fi

    printf '\n==> Configuring %s preset\n' "$preset"
    cmake --preset "$preset" -DAGENT_ENABLE_WARNINGS=ON "${ts_config[@]}" "${quickjs_config[@]}"

    printf '\n==> Building %s preset\n' "$preset"
    cmake --build --preset "$preset"

    printf '\n==> Testing %s preset\n' "$preset"
    ctest --preset "$preset" --output-on-failure
}

run_preset debug
run_preset release

printf '\nAll debug and release checks passed.\n'
