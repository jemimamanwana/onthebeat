#!/bin/sh
# Runs ON the QNX target AS ROOT (nohup), because sudo needs sockets and they go away:
#   echo qnxuser | sudo -S sh -c 'nohup sh ~/otb/netkill_manual.sh > /tmp/netkill.log 2>&1 &'
# Kills io-sock, gives SLM 5 s to restart it, then restarts it by hand with the image's own
# arguments (from /proc/boot/slm.cfg) and re-runs the image's start_net.sh.
ARGS="-m phy -m pci -m usb -d vtnet_pci"
ts() { date +%s.%N 2>/dev/null || date +%s; }
pid() { pidin -p io-sock 2>/dev/null | awk 'NR==2 {print $1}'; }
echo "start $(ts) io-sock pid $(pid)"
slay -s KILL io-sock
echo "killed $(ts)"
i=0; while [ $i -lt 10 ]; do sleep 0.5; i=$((i + 1)); echo "t+${i}x0.5s pid=$(pid) socket=$([ -e /dev/socket ] && echo yes || echo no)"; done
slmctl -n /dev/slm-init dead 2>&1 | head -5
slmctl -n /dev/slm-init active 2>&1 | grep -ic "io-sock"
echo "### slog (slm / io-sock)"; slog2info 2>/dev/null | grep -iE "slm|io-sock|vtnet" | tail -15
if [ ! -e /dev/socket ]; then
  echo "manual restart $(ts)"
  io-sock $ARGS &
  i=0; while [ ! -e /dev/socket ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
  echo "/dev/socket back $(ts) pid=$(pid)"
  sh $(which start_net.sh) ; echo "start_net.sh exit $? $(ts)"
  i=0; while [ $i -lt 40 ]; do a=$(ifconfig vtnet0 2>/dev/null | awk '/inet / {print $2}'); [ -n "$a" ] && break; sleep 0.25; i=$((i + 1)); done
  echo "vtnet0 address ${a:-none} $(ts)"
fi
pidin ar | grep -E "io-sock|dhcpcd|sshd" | grep -v grep
echo done
