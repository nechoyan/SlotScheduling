#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SIM_DIR="$ROOT_DIR/src/sim-llm"
SIM_BIN="$SIM_DIR/sim_llm"
RESULTS_DIR="$ROOT_DIR/results/llm_sim"
PLOTS_DIR="$RESULTS_DIR/plots"
TRACE_DIR="$RESULTS_DIR/traces"
CSV_PATH="$RESULTS_DIR/results.csv"
SUMMARY_PATH="$RESULTS_DIR/summary.csv"
SUMMARY_SCALE_PATH="$RESULTS_DIR/summary_scale.csv"
PYTHON_BIN="${PYTHON_BIN:-python3}"

MODE="${1:-smoke}"
shift || true

mkdir -p "$RESULTS_DIR" "$PLOTS_DIR" "$TRACE_DIR"

if [[ -x "$ROOT_DIR/.venv/bin/python" ]]; then
  PYTHON_BIN="$ROOT_DIR/.venv/bin/python"
fi

export MPLCONFIGDIR="${MPLCONFIGDIR:-$RESULTS_DIR/.mplconfig}"
export XDG_CACHE_HOME="${XDG_CACHE_HOME:-$RESULTS_DIR/.cache}"
mkdir -p "$MPLCONFIGDIR" "$XDG_CACHE_HOME"

if [[ "${SIM_RESET_RESULTS:-0}" == "1" ]]; then
  rm -f "$CSV_PATH" "$SUMMARY_PATH" "$SUMMARY_SCALE_PATH"
  rm -f "$TRACE_DIR"/*.csv "$RESULTS_DIR/README_paper.md" 2>/dev/null || true
fi

make -C "$SIM_DIR" clean all

case "$MODE" in
  smoke)
    "$SIM_BIN" --self-test
    "$SIM_BIN" --scheduler bmatch4 --seed 1 --nodes 16 --channels 4 \
      --offered-load 0.85 --delay 2 --warmup 128 --run 512 --deadline 32 \
      --csv "$CSV_PATH"
    "$SIM_BIN" --scheduler fp1x1 --seed 1 --nodes 16 --channels 4 \
      --offered-load 0.85 --delay 2 --warmup 128 --run 512 --deadline 32 \
      --csv "$CSV_PATH"
    ;;
  matrix)
    "$SIM_BIN" --matrix --csv "$CSV_PATH" "$@"
    ;;
  scale)
    "$SIM_BIN" --matrix-scale --csv "$CSV_PATH" "$@"
    ;;
  paper)
    "$SIM_BIN" --matrix --csv "$CSV_PATH" "$@"
    "$SIM_BIN" --paper-profile --scheduler bmatch4 --seed 1 --nodes 16 --channels 4 \
      --offered-load 0.95 --delay 2 --deadline 32 --emit-trace \
      --trace-window 64 --trace-path "$TRACE_DIR/trace_bmatch4_ch4_load0.95_d2_seed1.csv" \
      --csv "$TRACE_DIR/trace_runs.csv"
    "$SIM_BIN" --paper-profile --scheduler fp1x1 --seed 1 --nodes 16 --channels 4 \
      --offered-load 0.95 --delay 2 --deadline 32 --emit-trace \
      --trace-window 64 --trace-path "$TRACE_DIR/trace_fp1x1_ch4_load0.95_d2_seed1.csv" \
      --csv "$TRACE_DIR/trace_runs.csv"
    ;;
  single)
    "$SIM_BIN" --csv "$CSV_PATH" "$@"
    ;;
  *)
    echo "Usage: $0 [smoke|matrix|scale|paper|single ...sim_llm args]" >&2
    exit 2
    ;;
esac

if [[ "$MODE" == "scale" ]]; then
  "$PYTHON_BIN" "$ROOT_DIR/scripts/plot_llm_sim.py" \
    --csv "$CSV_PATH" \
    --summary "$SUMMARY_PATH" \
    --summary-scale "$SUMMARY_SCALE_PATH" \
    --out-dir "$PLOTS_DIR" \
    --scale
elif [[ "$MODE" == "paper" ]]; then
  "$PYTHON_BIN" "$ROOT_DIR/scripts/plot_llm_sim.py" \
    --csv "$CSV_PATH" \
    --summary "$SUMMARY_PATH" \
    --summary-scale "$SUMMARY_SCALE_PATH" \
    --trace-dir "$TRACE_DIR" \
    --out-dir "$PLOTS_DIR" \
    --paper
else
  "$PYTHON_BIN" "$ROOT_DIR/scripts/plot_llm_sim.py" \
    --csv "$CSV_PATH" \
    --summary "$SUMMARY_PATH" \
    --out-dir "$PLOTS_DIR"
fi

echo "Results CSV: $CSV_PATH"
echo "Summary CSV: $SUMMARY_PATH"
if [[ "$MODE" == "scale" ]]; then
  echo "Scale summary CSV: $SUMMARY_SCALE_PATH"
fi
if [[ "$MODE" == "paper" ]]; then
  echo "Scale summary CSV: $SUMMARY_SCALE_PATH"
  echo "Trace dir:   $TRACE_DIR"
  echo "Paper README: $RESULTS_DIR/README_paper.md"
fi
echo "Plots dir:   $PLOTS_DIR"
