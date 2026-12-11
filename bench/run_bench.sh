#!/usr/bin/env bash
# Run the otb_sync matrix on a Linux host and write one labelled JSON per run.
# Linux port of the benchmark harness, kept for portability. No results are published, per
# the organisers' licence guidance: the output folders are in .gitignore.
#
#   ENV_LABEL  required, stamped into every result, e.g.
#              "WSL2 VM (Hyper-V) on <host CPU>, Ubuntu 24.04, kernel 6.6 - VM timing"
#   OUT        output directory (default results/<date>_linux)
#   RECORDS    default "100 201 203 208"   RUN_SECONDS  default 300
#   POLICY     other|fifo (fifo needs root)  CPUS  cpu list to pin to (taskset), e.g. 3
#   HOGS       space-separated hog counts to run, default "0 4"
#   THERAPY    "socket": the shock goes through a daemon over a Unix socket (otb_sync -T)
#   CHECK      1: the daemon refuses requests already past their deadline (otb_sync -K)
#   OTB_SYNC   binary to run (default ./build/otb_sync). For SCHED_FIFO without running the
#              whole script as root, give a copy on a Linux filesystem that has
#              cap_sys_nice,cap_ipc_lock set (WSL's /mnt/c cannot hold capabilities); it must
#              be byte-identical to the fresh build, or the script refuses to run.
#
# Usage: ENV_LABEL="..." CPUS=3 bash bench/run_bench.sh
set -euo pipefail
cd "$(dirname "$0")/.."
: "${ENV_LABEL:?set ENV_LABEL to describe the machine; VM runs must say VM}"
OUT=${OUT:-results/$(date +%Y%m%d)_linux}
RECORDS=${RECORDS:-"100 201 203 208"}
SECONDS_RUN=${RUN_SECONDS:-300}   # not SECONDS: that is a bash built-in
POLICY=${POLICY:-other}
HOGS=${HOGS:-"0 4"}
PIN=()
[ -n "${CPUS:-}" ] && PIN=(taskset -c "$CPUS")

make -s -B posix   # always rebuild: mounted-filesystem timestamps can be stale
OTB_SYNC=${OTB_SYNC:-./build/otb_sync}
if [ "$OTB_SYNC" != ./build/otb_sync ] && ! cmp -s build/otb_sync "$OTB_SYNC"; then
  echo "$OTB_SYNC differs from build/otb_sync: copy it again (and re-apply setcap)"; exit 1
fi
mkdir -p "$OUT"
for r in $RECORDS; do
  for h in $HOGS; do
    tag="${r}_${POLICY}_h${h}${CPUS:+_cpu$CPUS}${THERAPY:+_T$THERAPY}${CHECK:+_K}"
    echo "== $tag"
    "${PIN[@]}" "$OTB_SYNC" -r "ml/data/bin/$r" -s "$SECONDS_RUN" -p "$POLICY" -H "$h" ${THERAPY:+-T "$THERAPY"} ${CHECK:+-K} \
      -E "$ENV_LABEL; cpus=${CPUS:-all}" -j "$OUT/$tag.json" -c "$OUT/$tag.csv" | grep -E "beats|time to shock|wake|epsilon|therapyd|blocked|lost"
  done
done
python3 bench/summarize.py "$OUT"
