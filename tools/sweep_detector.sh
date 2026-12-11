#!/usr/bin/env bash
# Detector parameter sweep on the DS1 TUNING set only (de Chazal split).
# DS2 is never used here; it is evaluated once, after a configuration is chosen.
#
# Reads one configuration per line on stdin:
#   f_n d_n confirm thr_num thr_den tw_num tw_den amp_num amp_den slope_num slope_den
# Writes CSV on stdout (order may vary: jobs run in parallel).
#
# Usage: bash tools/grid.sh v2 | bash tools/sweep_detector.sh [jobs] > results/sweep_ds1_v2.csv
set -euo pipefail
cd "$(dirname "$0")/.."
JOBS=${1:-$(nproc)}
DS1="101 106 108 109 112 114 115 116 118 119 122 124 201 203 205 207 208 209 215 220 223 230"

# Work on a local copy: reading records through a slow mounted filesystem dominates otherwise.
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/bin" "$WORK/src"
for r in $DS1; do cp ml/data/bin/$r.ecg ml/data/bin/$r.ann ml/data/bin/$r.exc "$WORK/bin/"; done
cp -r core tests "$WORK/src/"

run_one() {
  local fn=$1 dn=$2 cf=$3 tn=$4 td=$5 wn=$6 wd=$7 an=$8 ad=$9 sn=${10} sd=${11}
  local bin="$WORK/ev_$(echo "$*" | tr ' ' _)"
  gcc -std=c11 -O2 -DRD_F_N=$fn -DRD_D_N=$dn -DRD_CONFIRM=$cf -DTHR_NUM=$tn -DTHR_DEN=$td \
      -DTW_NUM=$wn -DTW_DEN=$wd -DAMP_NUM=$an -DAMP_DEN=$ad -DSLOPE_NUM=$sn -DSLOPE_DEN=$sd \
      -o "$bin" "$WORK/src/tests/eval_detector.c" "$WORK/src/core/rdetect.c" "$WORK/src/core/otbfile.c"
  local out tot dly rst
  out=$("$bin" "$WORK/bin" $DS1)
  tot=$(echo "$out" | awk '/^TOTAL/ {print $5","$6}')
  dly=$(echo "$out" | awk '/^decision delay/ {print $10","$12","$14}')
  rst=$(echo "$out" | awk '/^R estimate/ {print $12}')
  echo "$fn,$dn,$cf,$tn/$td,$wn/$wd,$an/$ad,$sn/$sd,$tot,$dly,$rst"
  rm -f "$bin"
}
export -f run_one
export WORK DS1

echo "f_n,d_n,confirm,thr,tw,amp,slope,se,ppv,delay_p50_ms,delay_p95_ms,delay_p99_ms,rest_p99_ms"
xargs -P "$JOBS" -L 1 bash -c 'run_one "$@"' _
