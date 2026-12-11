#!/usr/bin/env bash
# Copy the QNX build and replay records to the QEMU guest (~qnxuser/otb).
#
#   bash image/deploy.sh                    binaries from build/qnx-x86_64 + default records
#   RECORDS="100 201" bash image/deploy.sh
#   bash image/otb_ssh.sh 'cd otb && ./hello'   run something there
set -euo pipefail
cd "$(dirname "$0")/.."
KEY=${KEY:-$HOME/.ssh/otb_qnx}
SSH_PORT=${SSH_PORT:-2222}
RECORDS=${RECORDS:-"100 201 203 208"}
OPTS=(-i "$KEY" -o UserKnownHostsFile="$HOME/.ssh/otb_known_hosts" -o ConnectTimeout=20)
BIN=build/qnx-x86_64
[ -d "$BIN" ] || { echo "no $BIN: run 'make qnx' / 'make posix-qnx' first"; exit 1; }
ssh "${OPTS[@]}" -p "$SSH_PORT" qnxuser@127.0.0.1 'mkdir -p otb/data otb/incoming'
files=()
for f in "$BIN"/*; do [ -f "$f" ] && [ -x "$f" ] && files+=("$f"); done
# stage, then rename into place: a running executable cannot be overwritten, but can be replaced
scp -q "${OPTS[@]}" -P "$SSH_PORT" "${files[@]}" qnxuser@127.0.0.1:otb/incoming/
ssh "${OPTS[@]}" -p "$SSH_PORT" qnxuser@127.0.0.1 'for f in otb/incoming/*; do mv -f "$f" otb/; done'
recs=()
for r in $RECORDS; do recs+=("ml/data/bin/$r.ecg" "ml/data/bin/$r.ann"); done
scp -q "${OPTS[@]}" -P "$SSH_PORT" "${recs[@]}" qnxuser@127.0.0.1:otb/data/
# the dashboard the QNX gateway serves (static files, no build step)
scp -q -r "${OPTS[@]}" -P "$SSH_PORT" dashboard qnxuser@127.0.0.1:otb/
echo "deployed: $(for f in "${files[@]}"; do basename "$f"; done | tr '\n' ' ')+ records $RECORDS"
