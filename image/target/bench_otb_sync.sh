#!/bin/sh
# Runs ON the QNX target, as root: the otb_sync matrix, one labelled JSON + CSV per run.
# Started by bench/run_bench_qnx.sh; writes $OUT/DONE when finished.
#   ENV_LABEL  RECORDS  HOGS  RUN_SECONDS  TICKS (clock periods in ns, "default" = leave it)  OUT
#   THERAPY    shock driver modes: "none" (in-process edge, default), "pi", "fixed" (otb_sync -T)
#   CHECK      1: the driver refuses requests already past their deadline (otb_sync -K)
cd "$(dirname "$0")" || exit 1
: "${ENV_LABEL:?}" "${OUT:?}"
RECORDS=${RECORDS:-"100 201"}
HOGS=${HOGS:-"0 4"}
RUN_SECONDS=${RUN_SECONDS:-300}
THERAPY=${THERAPY:-none}
TICKS=${TICKS:-default}   # setting ClockPeriod returns ENOTSUP on the SDP 8.0 quick-start image
mkdir -p "$OUT"; rm -f "$OUT/DONE"
slay -f supervisor 2>/dev/null; sleep 1        # nothing else of ours competing
orig=$(./clockperiod | awk '{print $3}')
for tick in $TICKS; do
  if [ "$tick" = default ]; then ./clockperiod "$orig" >/dev/null; else ./clockperiod "$tick" >/dev/null; fi
  cp=$(./clockperiod | awk '{print $3}')
  for r in $RECORDS; do
    for h in $HOGS; do
     for th in $THERAPY; do
      tag="${r}_fifo_h${h}_tick${cp}"; topt=""
      [ "$th" != none ] && { tag="${tag}_T${th}"; topt="-T $th"; }
      [ "$th" != none ] && [ -n "${CHECK:-}" ] && { tag="${tag}_K"; topt="$topt -K"; }
      echo "== $tag" >> "$OUT/progress.log"
      ./otb_sync -r "data/$r" -s "$RUN_SECONDS" -p fifo -H "$h" $topt \
        -E "$ENV_LABEL; clock period ${cp} ns" -j "$OUT/$tag.json" -c "$OUT/$tag.csv" >> "$OUT/progress.log" 2>&1
     done
    done
  done
done
./clockperiod "$orig" >/dev/null
touch "$OUT/DONE"
