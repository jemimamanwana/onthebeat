#!/bin/sh
# Runs ON the QNX target (ksh/sh): P5 bring-up check.
#   bash image/otb_ssh.sh 'sh -s' < image/target/p5_check.sh
# Restarts the system on record 100, reads /dev/beat, then injects every fault.
cd ~/otb || exit 1
pw() { echo qnxuser; }
pw | sudo -S -p '' slay -f supervisor 2>/dev/null; sleep 1
pw | sudo -S -p '' sh -c "nohup ./supervisor -r $HOME/otb/data/100 > $HOME/otb/sup.log 2>&1 &"
sleep 12
echo "### hr (expect about 75 on record 100)"; cat /dev/beat/hr
pid=$(awk '/^ai_analyst pid/ {print $3; exit}' /dev/beat/advisories | tr -d ,)
echo "### kill -9 ai_analyst (pid $pid)"; pw | sudo -S -p '' kill -9 "$pid"; sleep 1
echo "### faults: crash, hang, leak"
echo crash > /dev/beat/ctl; sleep 1
echo hang > /dev/beat/ctl; sleep 1.5
echo leak > /dev/beat/ctl; sleep 3
echo "### asystole for 5 s, then normal"
echo asystole > /dev/beat/ctl; sleep 5; echo normal > /dev/beat/ctl; sleep 6
for f in hr alarms health latency; do echo "### /dev/beat/$f"; cat /dev/beat/$f; done
echo "### /dev/beat/sync"; head -3 /dev/beat/sync
echo "### supervisor log (faults)"; grep -E "fault|killed|missed|recovered|RAISED|cleared|failed" sup.log
