#!/usr/bin/env bash
set -euo pipefail

# Bob-C Toolchain & Environment Doctor (zero Node.js / npm dependencies)
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
JSON_MODE=0
if [[ "${1:-}" == "--json" ]]; then JSON_MODE=1; fi

check_tool() {
    local name="$1"
    local cmd="$2"
    if command -v "$cmd" >/dev/null 2>&1; then
        local ver
        ver="$("$cmd" --version 2>&1 | head -n 1 | tr '"' "'" )"
        echo "OK|$name|$cmd|$ver"
    else
        echo "MISSING|$name|$cmd|"
    fi
}

RESULTS=()
RESULTS+=("$(check_tool "C23 compiler (clang)" clang)")
RESULTS+=("$(check_tool "C++20 compiler (clang++)" clang++)")
RESULTS+=("$(check_tool "CMake" cmake)")
RESULTS+=("$(check_tool "Ninja" ninja)")
RESULTS+=("$(check_tool "LLD / wasm-ld" wasm-ld)")
RESULTS+=("$(check_tool "Binaryen wasm-opt" wasm-opt)")
RESULTS+=("$(check_tool "Binaryen wasm-dis" wasm-dis)")
RESULTS+=("$(check_tool "CBMC" cbmc)")
RESULTS+=("$(check_tool "Java (for TLC)" java)")
RESULTS+=("$(check_tool "Python 3" python3)")
RESULTS+=("$(check_tool "Docker" docker)")

TLC_JAR="${BOBC_TLC_JAR:-/home/antigravity/refs/tools/tla2tools.jar}"
if [[ -f "$TLC_JAR" ]]; then
    RESULTS+=("OK|TLA+ TLC jar|$TLC_JAR|present")
else
    RESULTS+=("MISSING|TLA+ TLC jar|$TLC_JAR|not found")
fi

if command -v antt >/dev/null 2>&1; then
    RESULTS+=("OK|AnTT prover|antt|$(antt --version 2>&1 | head -n 1)")
else
    RESULTS+=("BLOCKED|AnTT prover|antt|not installed (see formal/README.md)")
fi

if command -v antt-polyglot >/dev/null 2>&1; then
    RESULTS+=("OK|AnTT-Polyglot|antt-polyglot|$(antt-polyglot --version 2>&1 | head -n 1)")
else
    RESULTS+=("BLOCKED|AnTT-Polyglot|antt-polyglot|not installed (see formal/README.md)")
fi

if [[ "$JSON_MODE" -eq 1 ]]; then
    echo "{"
    echo "  \"workspace\": \"$ROOT_DIR\","
    echo "  \"host_arch\": \"$(uname -m)\","
    echo "  \"host_os\": \"$(uname -srm)\","
    echo "  \"cpu_cores\": $(nproc 2>/dev/null || echo 1),"
    echo "  \"tools\": ["
    for i in "${!RESULTS[@]}"; do
        IFS='|' read -r st nm cmd ver <<< "${RESULTS[$i]}"
        comma=","
        if [[ "$i" -eq $((${#RESULTS[@]} - 1)) ]]; then comma=""; fi
        echo "    {\"name\":\"$nm\",\"command\":\"$cmd\",\"status\":\"$st\",\"version\":\"$ver\"}$comma"
    done
    echo "  ]"
    echo "}"
else
    echo "Bob-C Doctor — Workspace: $ROOT_DIR"
    echo "Host: $(uname -srm) | Arch: $(uname -m) | Cores: $(nproc 2>/dev/null || echo 1)"
    echo "------------------------------------------------------------------------"
    for row in "${RESULTS[@]}"; do
        IFS='|' read -r st nm cmd ver <<< "$row"
        printf "  [%-7s] %-24s (%s) %s\n" "$st" "$nm" "$cmd" "$ver"
    done
fi
