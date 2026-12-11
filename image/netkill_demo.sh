#!/usr/bin/env bash
# Host side: kill the QNX network stack mid-Sync-run from the SERIAL console and show that
# shocks keep landing on the beat and the supervisor's netguard restores the network.
#   bash image/netkill_demo.sh            (guest booted with image/run_qemu.sh, deployed)
# Pass/fail and counts only: following the organisers' guidance on the QNX licence, it
# prints no restore timings of the network stack (a QNX component).
set -euo pipefail
cd "$(dirname "$0")/.."
SSH=(bash image/otb_ssh.sh)
CON=(python3 tools/qnx_console.py --timeout 60)
sock_restarts() { "${SSH[@]}" "awk '\$1==\"io-sock\" {print \$3}' /dev/beat/health" 2>/dev/null || true; }
echo "### start the system with the network guard (-N), record 201 (AF), Sync mode"
"${SSH[@]}" 'cd otb; echo qnxuser | sudo -S -p "" slay -f supervisor 2>/dev/null; sleep 1;
  echo qnxuser | sudo -S -p "" sh -c "nohup ./supervisor -N -r $HOME/otb/data/201 > $HOME/otb/sup.log 2>&1 &"'
sleep 15
echo "### serial console: before"
"${CON[@]}" 'sed -n 2p /dev/beat/sync; sed -n "s/^verdicts: //p" /dev/beat/sync'
before=$(sock_restarts)
echo "### serial console: slay -s KILL io-sock"
"${CON[@]}" 'echo qnxuser | sudo -S -p "" slay -s KILL io-sock' || true
# end to end from the HOST, through QEMU's port forward: is the dashboard reachable again?
back=""
for i in $(seq 1 120); do
  if curl -s -m 1 -o /dev/null http://127.0.0.1:8080/; then back=1; break; fi; sleep 0.25
done
[ -n "$back" ] && echo "pass: the host reaches the dashboard again" || echo "FAIL: the host cannot reach the dashboard after 30 s"
sleep 5
echo "### serial console: after"
"${CON[@]}" 'sed -n 2p /dev/beat/sync; sed -n "s/^verdicts: //p" /dev/beat/sync; sed -n "s/^  \(safety path meanwhile\)/  \1/p" /dev/beat/health'
after=$(sock_restarts)
if [ -n "$after" ] && [ "$after" -gt "${before:-0}" ] 2>/dev/null; then
  echo "pass: io-sock restarted by the supervisor (restart count ${before:-?} -> $after)"
else
  echo "FAIL: io-sock restart count did not go up (${before:-?} -> ${after:-?})"
fi
echo "### ssh again (new io-sock, new sshd)"
"${SSH[@]}" 'echo "pass: ssh works again"'
