#!/usr/bin/env bash
# Core integration only: no editor, GPU, HTTP, process adapter or external grep.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
sdk="${1:-$root/../CyMCPSDK}"
quickjs="${2:-}"
for mode in OFF ON; do
    build="$root/build/mcp-portable-linux-$mode"
    args=(-S "$root/tests/mcp" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release
          "-DSX_CYMCP_SOURCE_DIR=$sdk" "-DCYMCP_BUILD_CODE_MODE=$mode" -DCYMCP_ENABLE_INSIGHT=OFF)
    if [[ -n "$quickjs" ]]; then args+=("-DCYMCP_QUICKJS_SOURCE_DIR=$quickjs"); fi
    cmake "${args[@]}"
    cmake --build "$build" --parallel 2
    ctest --test-dir "$build" --output-on-failure --parallel 4
    # Separate processes exercise parallel independent resource stores and VMs.
    pids=()
    for i in 1 2 3 4; do
        "$build/ShaderixelMcpGatewayTests" > "$build/parallel-$i.log" &
        pids+=("$!")
    done
    status=0
    for job in "${pids[@]}"; do wait "$job" || status=1; done
    if [[ "$status" != 0 ]]; then cat "$build"/parallel-*.log; exit 1; fi
done
