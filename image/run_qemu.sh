#!/usr/bin/env bash
# Boot the QNX SDP 8.0 QEMU quick-start image headless, without root.
#
# The stock launcher (mkqnximage --run / runimage) needs sudo to set up a bridge. This uses
# QEMU user-mode networking instead and forwards the ports we need, and boots from a qcow2
# overlay so the pristine quick-start disk is never modified.
#
#   QNX_IMG   quick-start dir with output/ifs.bin and output/disk-qemu.vmdk
#             (default ~/qnx800/images/qemu/qemu)
#   OTB_VM    working dir for the overlay, pid, serial log (default ~/otb-qemu)
#   CPUS      guest CPUs (default 4)   RAM  guest RAM (default 2G)
#   SSH_PORT  host port forwarded to guest 22   (default 2222)
#   WEB_PORT  host port forwarded to guest 8080 (default 8080)
#   ACCEL     kvm (default when /dev/kvm is writable) or tcg (pure emulation, slower)
#   SERIAL_PORT  serial console on 127.0.0.1:<port> (default 4555); tools/qnx_console.py talks to it
#
#   bash image/run_qemu.sh          start in the background
#   bash image/run_qemu.sh fg       run in the foreground (use this on WSL: WSL stops an idle
#                                   distro, and a daemonized QEMU with it, soon after the
#                                   last wsl.exe session exits; keep this terminal open)
#   bash image/run_qemu.sh stop     stop it
#   bash image/run_qemu.sh reset    stop and throw away the overlay (fresh image next boot)
set -euo pipefail
QNX_IMG=${QNX_IMG:-$HOME/qnx800/images/qemu/qemu}
OTB_VM=${OTB_VM:-$HOME/otb-qemu}
CPUS=${CPUS:-4}
RAM=${RAM:-2G}
SSH_PORT=${SSH_PORT:-2222}
WEB_PORT=${WEB_PORT:-8080}
SERIAL_PORT=${SERIAL_PORT:-4555}
mkdir -p "$OTB_VM"
PID="$OTB_VM/qemu.pid"

stop() {
  if [ -s "$PID" ] && kill -0 "$(cat "$PID")" 2>/dev/null; then
    kill "$(cat "$PID")"; echo "stopped QEMU (pid $(cat "$PID"))"
  fi
  rm -f "$PID"
}
case "${1:-start}" in
  stop) stop; exit 0 ;;
  reset) stop; rm -f "$OTB_VM/overlay.qcow2"; echo "overlay removed"; exit 0 ;;
  start|fg) ;;
  *) echo "usage: $0 [start|fg|stop|reset]"; exit 1 ;;
esac

[ -f "$QNX_IMG/output/ifs.bin" ] || { echo "no $QNX_IMG/output/ifs.bin: unpack the quick-start image first"; exit 1; }
if [ -s "$PID" ] && kill -0 "$(cat "$PID")" 2>/dev/null; then echo "already running (pid $(cat "$PID"))"; exit 0; fi
if [ ! -f "$OTB_VM/overlay.qcow2" ]; then
  qemu-img create -q -f qcow2 -F vmdk -b "$QNX_IMG/output/disk-qemu.vmdk" "$OTB_VM/overlay.qcow2"
fi
ACCEL_ARGS=(-accel tcg,thread=multi -cpu max)
if [ "${ACCEL:-kvm}" = kvm ] && [ -w /dev/kvm ]; then ACCEL_ARGS=(-enable-kvm -cpu host); fi

# Mirrors runimage's x86_64 arguments (IDE disk, virtio-net, virtio-rng, -kernel ifs.bin),
# minus the bridge and the GL display.
qemu-system-x86_64 -smp "$CPUS" "${ACCEL_ARGS[@]}" -m "$RAM" \
  -drive file="$OTB_VM/overlay.qcow2",if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:"$SSH_PORT"-:22,hostfwd=tcp:127.0.0.1:"$WEB_PORT"-:8080 \
  -device virtio-net-pci,netdev=net0,mac=52:54:00:cf:bf:ed \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -kernel "$QNX_IMG/output/ifs.bin" \
  -display none -vga none \
  -chardev socket,id=ser0,host=127.0.0.1,port="$SERIAL_PORT",server=on,wait=off,logfile="$OTB_VM/serial.log" \
  -serial chardev:ser0 \
  -pidfile "$PID" $([ "${1:-start}" = fg ] || echo -daemonize) &
QPID=$!
sleep 1
echo "QEMU started (pid $(cat "$PID")): serial 127.0.0.1:$SERIAL_PORT (log $OTB_VM/serial.log), ssh 127.0.0.1:$SSH_PORT"
if [ "${1:-start}" = fg ]; then trap 'kill $QPID 2>/dev/null' INT TERM; wait $QPID; rm -f "$PID"; fi
