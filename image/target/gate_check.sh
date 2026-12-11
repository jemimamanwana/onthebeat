#!/bin/sh
# Runs ON the QNX target: the lead-off gate end to end.
#   bash image/otb_ssh.sh 'sh -s' < image/target/gate_check.sh
# Starts the system on record 100, pulls the lead for 4 s, puts it back, and shows that no
# shock fired while it was off, that the next 4 beats were locked out, and that shocks resumed.
cd ~/otb || exit 1
pw() { echo qnxuser; }
pw | sudo -S -p '' slay -f supervisor 2>/dev/null; sleep 1
pw | sudo -S -p '' sh -c "nohup ./supervisor -r $HOME/otb/data/100 > $HOME/otb/sup.log 2>&1 &"
sleep 10
v() { sed -n 's/^verdicts: //p' /dev/beat/sync; }
echo "### before (10 s of record 100)"; sed -n '2,3p' /dev/beat/sync; v
echo leadoff > /dev/beat/ctl; sleep 4
echo "### lead off for 4 s"; sed -n '2,3p' /dev/beat/sync; v
grep -E "^active" /dev/beat/alarms
echo normal > /dev/beat/ctl; sleep 1.5
echo "### 1.5 s after the lead is back"; sed -n '3p' /dev/beat/sync
sleep 6
echo "### 7.5 s after the lead is back"; sed -n '2,3p' /dev/beat/sync; v
echo "### last shocks"; sed -n '/^last shocks/,$p' /dev/beat/sync | tail -8
echo "### alarms"; cat /dev/beat/alarms
