#!/usr/bin/env bash
# Run a command on the QEMU guest as qnxuser:  bash image/otb_ssh.sh 'uname -a'
KEY=${KEY:-$HOME/.ssh/otb_qnx}
exec ssh -i "$KEY" -o UserKnownHostsFile="$HOME/.ssh/otb_known_hosts" -o ConnectTimeout=20 \
  -p "${SSH_PORT:-2222}" qnxuser@127.0.0.1 "$@"
