#!/usr/bin/env bash
# One-time: install an SSH key for qnxuser on the QEMU guest (over the serial console),
# then check that ssh works. Afterwards image/deploy.sh and image/otb_ssh.sh use the key.
#
#   KEY  private key to use (default ~/.ssh/otb_qnx, generated if missing)
set -euo pipefail
cd "$(dirname "$0")/.."
KEY=${KEY:-$HOME/.ssh/otb_qnx}
SSH_PORT=${SSH_PORT:-2222}
mkdir -p "$(dirname "$KEY")"
[ -f "$KEY" ] || ssh-keygen -q -t ed25519 -N "" -C otb-qnx -f "$KEY"
PUB=$(cat "$KEY.pub")
python3 tools/qnx_console.py --wait-boot 180 \
  "mkdir -p ~/.ssh && chmod 700 ~/.ssh && grep -qxF '$PUB' ~/.ssh/authorized_keys 2>/dev/null || echo '$PUB' >> ~/.ssh/authorized_keys; chmod 600 ~/.ssh/authorized_keys; echo key installed"
ssh -i "$KEY" -p "$SSH_PORT" -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile="$HOME/.ssh/otb_known_hosts" \
  -o ConnectTimeout=20 qnxuser@127.0.0.1 'echo ssh ok: $(uname -sr) as $(id -un)'
