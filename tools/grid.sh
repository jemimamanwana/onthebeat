#!/usr/bin/env bash
# Parameter grids for tools/sweep_detector.sh (DS1 only). One configuration per line:
#   f_n d_n confirm thr_num thr_den tw_num tw_den amp_num amp_den slope_num slope_den
# v1: slope-energy path only (amplitude path off).
# v2: adds the amplitude path, around the best v1 region.
set -euo pipefail
case "${1:-v2}" in
v1)
  for fn in 4 6 8; do for dn in 2 3 4; do for cf in 1 2 3 4 6; do
  for thr in "1 3" "2 5" "9 20" "1 2"; do for tw in "1 2" "2 3"; do
    echo "$fn $dn $cf $thr $tw 0 2 1 2"
  done; done; done; done; done ;;
v2)
  for dn in 2 4; do for cf in 2 3 4; do for thr in "1 3" "2 5" "9 20"; do
  for amp in "0 2" "1 3" "1 2" "3 5" "7 10"; do for slope in "1 3" "1 2" "2 3"; do
    echo "8 $dn $cf $thr 2 3 $amp $slope"
  done; done; done; done; done ;;
*) echo "usage: $0 v1|v2" >&2; exit 2 ;;
esac
