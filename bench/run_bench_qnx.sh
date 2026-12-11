#!/usr/bin/env bash
# Run the otb_sync matrix on the QNX QEMU guest and fetch the results.
# The same otb_sync source as the Linux port (bench/run_bench.sh). bench/summarize.py keeps
# counts, pass/fail and time from R to shock only (see the README's note on the QNX licence).
#
#   ENV_LABEL  required; must say it is a VM, e.g.
#              "QNX 8.0 quick-start, QEMU 8.2.2 KVM guest (4 vCPU, 2 GB) on WSL2 on i7-1255U - nested VM timing"
#   RECORDS (default "100 201")  HOGS (default "0 4")  RUN_SECONDS (default 300)
#   TICKS   clock periods to test in ns, "default" = as booted (default "default"; ClockPeriod cannot be changed on the 8.0 quick-start image)
#   OUT     local results dir (default results/<date>_qnx_qemu)
#   THERAPY shock driver modes, e.g. "pi fixed" (default "none": the in-process edge)
#   CHECK   1: the driver refuses requests already past their deadline (otb_sync -K)
#
# Usage: ENV_LABEL="..." bash bench/run_bench_qnx.sh      (needs image/deploy.sh done)
set -euo pipefail
cd "$(dirname "$0")/.."
: "${ENV_LABEL:?set ENV_LABEL to describe the machine; VM runs must say VM}"
OUT=${OUT:-results/$(date +%Y%m%d)_qnx_qemu}
REMOTE=bench_$(date +%H%M%S)
SSH=(bash image/otb_ssh.sh)
KEY=${KEY:-$HOME/.ssh/otb_qnx}
RHOME=$("${SSH[@]}" 'echo $HOME')   # sudo changes HOME, so pass absolute paths

"${SSH[@]}" 'cat > otb/bench_otb_sync.sh && chmod +x otb/bench_otb_sync.sh' < image/target/bench_otb_sync.sh
"${SSH[@]}" "echo qnxuser | sudo -S -p '' env ENV_LABEL='$ENV_LABEL' OUT=$RHOME/otb/$REMOTE \
  RECORDS='${RECORDS:-100 201}' HOGS='${HOGS:-0 4}' RUN_SECONDS='${RUN_SECONDS:-300}' TICKS='${TICKS:-default}' THERAPY='${THERAPY:-none}' CHECK='${CHECK:-}' \
  sh -c 'nohup $RHOME/otb/bench_otb_sync.sh > /dev/null 2>&1 &'"
echo "started on the target in ~/otb/$REMOTE; waiting (ssh may stall while hog threads own every CPU)"
until "${SSH[@]}" "test -f otb/$REMOTE/DONE" 2>/dev/null; do sleep 30; done
mkdir -p "$OUT"
scp -q -i "$KEY" -o UserKnownHostsFile="$HOME/.ssh/otb_known_hosts" -P "${SSH_PORT:-2222}" \
  "qnxuser@127.0.0.1:otb/$REMOTE/*" "$OUT/"
# Keep counts, pass/fail and the time from R to our shock; drop the timings of QNX itself
# (timer wake-up, sample age, epsilon, how long a send blocked) before anything is committed.
python3 - "$OUT" <<'PY'
import glob, json, os, re, sys
d = sys.argv[1]
for p in glob.glob(os.path.join(d, "*.json")):
    j = json.load(open(p, encoding="utf8"))
    for k in ("timer_wake", "sample_age", "sender_blocked", "epsilon"):
        j.pop(k, None)
    open(p, "w", encoding="utf8", newline="\n").write(json.dumps(j, indent=2) + "\n")
log = os.path.join(d, "progress.log")
if os.path.exists(log):
    keep = [l for l in open(log, encoding="utf8")
            if not re.match(r"(timer wake latency|sample age at use|sender blocked per request|epsilon check)", l)]
    open(log, "w", encoding="utf8", newline="\n").writelines(keep)
PY
grep -E "^==|beats|time to shock" "$OUT/progress.log"
python3 bench/summarize.py "$OUT"
