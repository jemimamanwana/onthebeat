#!/bin/sh
# Runs ON the QNX target: starts the full system with the gateway on record 201 (AF), Sync mode.
#   bash image/otb_ssh.sh 'sh -s' < image/target/p6_check.sh
# Then open http://localhost:8080 on the host (QEMU forwards 8080).
cd ~/otb || exit 1
pw() { echo qnxuser; }
pw | sudo -S -p '' slay -f supervisor 2>/dev/null; pw | sudo -S -p '' slay -f hog 2>/dev/null; sleep 1
pw | sudo -S -p '' sh -c "nohup ./supervisor -r $HOME/otb/data/201 \
  -E 'QNX 8.0 quick-start image, QEMU KVM guest (4 vCPU) on WSL2 - VM timing' > $HOME/otb/sup.log 2>&1 &"
sleep 4
cat /dev/beat/health
grep -i "gateway\|dashboard\|listen" sup.log | head
