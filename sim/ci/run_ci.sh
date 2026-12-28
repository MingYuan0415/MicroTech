#!/bin/sh
# Simulator CI entry: build + config drift + staged parity + per-scenario
# deterministic sessions (each scenario gets a fresh sim process and a
# fresh NVS directory). Product fixtures take precedence over shared ones.
#
# Usage: sim/ci/run_ci.sh [build-dir] [--product ID] [--scenario NAME]... [--log-dir DIR]
#        [--no-build] [--jobs N] [--keep-going]
set -e

BUILD="build/sim"
SCENARIOS=""
LOG_DIR=""
NO_BUILD=0
JOBS=1
KEEP_GOING=0

usage() {
    cat <<'EOF'
usage: sim/ci/run_ci.sh [build-dir] [--product ID] [--scenario NAME]... [--log-dir DIR]
                        [--no-build] [--jobs N] [--keep-going]

  --product ID    select the simulator product (defaults to SIM_PRODUCT or mosaico_reference)
  --no-build      reuse an existing build (CMake cache, binary and resources)
  --jobs N        run up to N scenarios concurrently (default: 1)
  --keep-going    continue after a failed scenario/assertion for diagnosis
                  (default: stop after the first failed scenario)
  --help          show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --product)
            [ $# -ge 2 ] || { echo "ERROR: --product needs an id" >&2; exit 2; }
            SIM_PRODUCT="$2"
            shift 2
            ;;
        --scenario)
            [ $# -ge 2 ] || { echo "ERROR: --scenario needs a name" >&2; exit 2; }
            SCENARIOS="$SCENARIOS $2"
            shift 2
            ;;
        --log-dir)
            [ $# -ge 2 ] || { echo "ERROR: --log-dir needs a path" >&2; exit 2; }
            LOG_DIR="$2"
            shift 2
            ;;
        --no-build)
            NO_BUILD=1
            shift
            ;;
        --jobs)
            [ $# -ge 2 ] || { echo "ERROR: --jobs needs a number" >&2; exit 2; }
            JOBS="$2"
            shift 2
            ;;
        --keep-going)
            KEEP_GOING=1
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        --*)
            echo "ERROR: unknown option $1" >&2
            exit 2
            ;;
        *)
            BUILD="$1"
            shift
            ;;
    esac
done

case "$JOBS" in
    ''|*[!0-9]*)
        echo "ERROR: --jobs must be an integer between 1 and 8" >&2
        exit 2
        ;;
esac
if [ "$JOBS" -lt 1 ] || [ "$JOBS" -gt 8 ]; then
    echo "ERROR: --jobs must be between 1 and 8" >&2
    exit 2
fi

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
if [ ! -d "$BUILD" ]; then
    if [ "$NO_BUILD" -eq 1 ]; then
        echo "ERROR: build directory not found: $BUILD" >&2
        exit 2
    fi
    mkdir -p "$BUILD" || {
        echo "ERROR: cannot create build directory: $BUILD" >&2
        exit 2
    }
fi
BUILD="$(cd "$BUILD" && pwd)"

if [ -z "$LOG_DIR" ]; then
    LOG_DIR="$ROOT/build/agent/sim/$(date +%Y%m%d-%H%M%S)-$$"
fi
mkdir -p "$LOG_DIR"
LOG_DIR="$(cd "$LOG_DIR" && pwd)"
echo "logs: $LOG_DIR"

SIM_PRODUCT="${SIM_PRODUCT:-mosaico_reference}"
SCENARIO_DIR="$ROOT/sim/ci/scenarios"
if [ "$SIM_PRODUCT" = "minimal" ]; then
    SCENARIO_DIR="$SCENARIO_DIR/minimal"
fi
SCENARIO_FILES=""
if [ -n "$SCENARIOS" ]; then
    for name in $SCENARIOS; do
        case "$name" in
            */*|"")
                echo "ERROR: invalid scenario name: $name" >&2
                exit 2
                ;;
            *.json)
                name="${name%.json}"
                ;;
        esac
        scenario="$ROOT/sim/ci/scenarios/$SIM_PRODUCT/$name.json"
        if [ ! -f "$scenario" ]; then
            scenario="$ROOT/sim/ci/scenarios/$name.json"
        fi
        [ -f "$scenario" ] || {
            echo "ERROR: unknown scenario: $name" >&2
            exit 2
        }
        SCENARIO_FILES="$SCENARIO_FILES $scenario"
    done
fi

# Keep the selected artifact stable while scenarios use their private data and ports.
exec 9>"$BUILD/.sim-ci-build.lock"
if [ "$NO_BUILD" -eq 1 ]; then
    flock -s 9
else
    flock 9
    cmake -S "$ROOT/sim" -B "$BUILD" -G Ninja \
        -DSIM_PRODUCT="$SIM_PRODUCT" >/dev/null
    if ! cmake --build "$BUILD" -- --quiet; then
        echo "ERROR: simulator build failed (logs: $LOG_DIR)" >&2
        exit 1
    fi
    python3 "$ROOT/sim/tools/build_context.py" --kind sim --build "$BUILD" \
        --artifact "$BUILD/microtech_sim" --out "$BUILD/build-context.json" >/dev/null
fi

python3 "$ROOT/sim/tools/build_context.py" --build "$BUILD" \
    --artifact "$BUILD/microtech_sim" --out "$LOG_DIR/build-context.json" \
    --reuse-product "$SIM_PRODUCT"
DEVICE_BUILD="$(sed -n 's/^SIM_FIRMWARE_BUILD:PATH=//p' "$BUILD/CMakeCache.txt")"
DEVICE_BUILD="${DEVICE_BUILD:-$ROOT/build}"
DEVICE_PRODUCT="$(sed -n 's/^#define MT_PRODUCT_NAME "\([^"]*\)"/\1/p' "$DEVICE_BUILD/mt_product_profile.h" 2>/dev/null | head -n 1)"
python3 "$ROOT/sim/ci/check_lv_conf.py" --mirror "$BUILD/gen_inc/sdkconfig.h" \
    --device "$DEVICE_BUILD/config/sdkconfig.h"

RUN_DIR="$(mktemp -d "${TMPDIR:-/tmp}/mt-ci.XXXXXX")"
cleanup() {
    rm -rf "$RUN_DIR"
}
trap cleanup EXIT INT TERM

SIM_PRODUCT_CACHE="$(sed -n 's/^SIM_PRODUCT:STRING=//p' "$BUILD/CMakeCache.txt" 2>/dev/null || true)"
if [ -d "$DEVICE_BUILD/esp-idf/main/app_res_fs" ] &&
        [ -n "$DEVICE_PRODUCT" ] &&
        [ "$SIM_PRODUCT_CACHE" = "$DEVICE_PRODUCT" ]; then
    diff -rq "$BUILD/sim_res_fs" "$DEVICE_BUILD/esp-idf/main/app_res_fs" \
        || { echo "ERROR: staged resources differ from device staging" >&2; exit 1; }
else
    echo "note: staging parity skipped for simulator=${SIM_PRODUCT_CACHE:-unknown} device=${DEVICE_PRODUCT:-unknown}"
fi

run_one() {
    scenario="$1"
    keep_flag=""
    if [ "$KEEP_GOING" -eq 1 ]; then
        keep_flag="--keep-going"
    fi
    sh "$ROOT/sim/ci/run_scenario.sh" \
        --build "$BUILD" --log-dir "$LOG_DIR" --run-dir "$RUN_DIR" \
        $keep_flag "$scenario"
}

failed=0
if [ -z "$SCENARIO_FILES" ]; then
    for scenario in "$SCENARIO_DIR"/*.json; do
        override="$SCENARIO_DIR/$SIM_PRODUCT/${scenario##*/}"
        if [ -f "$override" ]; then
            scenario="$override"
        fi
        SCENARIO_FILES="$SCENARIO_FILES $scenario"
    done
    for scenario in "$SCENARIO_DIR/$SIM_PRODUCT"/*.json; do
        if [ -f "$scenario" ] && [ ! -f "$SCENARIO_DIR/${scenario##*/}" ]; then
            SCENARIO_FILES="$SCENARIO_FILES $scenario"
        fi
    done
fi

if [ "$JOBS" -eq 1 ]; then
    for scenario in $SCENARIO_FILES; do
        if ! run_one "$scenario"; then
            failed=1
            if [ "$KEEP_GOING" -eq 0 ]; then
                break
            fi
        fi
    done
else
    # --jobs runs up to N scenarios concurrently. Without --keep-going, do
    # not start new scenarios after the first failure; already-running ones
    # finish.
    parallel_failed="$RUN_DIR/.parallel-scenario-failed"
    rm -f "$parallel_failed"
    export ROOT BUILD LOG_DIR RUN_DIR KEEP_GOING parallel_failed
    if ! printf '%s\n' $SCENARIO_FILES |
            xargs -P "$JOBS" -n 1 sh -c '
                scenario=$1
                if [ "$KEEP_GOING" -eq 0 ] && [ -e "$parallel_failed" ]; then
                    exit 0
                fi
                keep_flag=""
                if [ "$KEEP_GOING" -eq 1 ]; then
                    keep_flag="--keep-going"
                fi
                if ! sh "$ROOT/sim/ci/run_scenario.sh" \
                        --build "$BUILD" --log-dir "$LOG_DIR" \
                        --run-dir "$RUN_DIR" $keep_flag "$scenario"; then
                    if [ "$KEEP_GOING" -eq 0 ]; then
                        : > "$parallel_failed"
                    fi
                    exit 1
                fi
            ' sh; then
        failed=1
    fi
    if [ -e "$parallel_failed" ]; then
        failed=1
    fi
fi

if [ "$failed" -ne 0 ]; then
    echo "ERROR: scenario failures (logs: $LOG_DIR)" >&2
    exit 1
fi

echo "logs: $LOG_DIR"
echo "SIM CI GREEN"
