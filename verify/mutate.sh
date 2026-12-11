#!/usr/bin/env bash
# Mutation check for the CBMC proofs (docs/VERIFICATION.md, "Mutations are caught").
# Each mutation is one deliberate bug applied to a scratch copy of the sources (the real
# files are never touched). verify/prove.sh must then fail, and the named proof must be
# among the failures. Exit status 0 only if every mutation is caught.
#   bash verify/mutate.sh                (or: make mutate)
#   CBMC=/path/to/cbmc bash verify/mutate.sh
set -uo pipefail
cd "$(dirname "$0")/.."
command -v "${CBMC:-cbmc}" >/dev/null || { echo "cbmc not found: sudo apt install cbmc (or set CBMC=...)"; exit 2; }
ROOT=$(pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

caught=0; n=0
# mutate NAME FILE SED-EXPRESSION EXPECTED-PROOF
mutate() {
  local name=$1 file=$2 expr=$3 proof=$4 dir="$TMP/m$n"
  n=$((n+1))
  mkdir -p "$dir/targets"
  cp -r "$ROOT/core" "$ROOT/verify" "$dir/"
  cp -r "$ROOT/targets/qnx" "$dir/targets/"           # verify/check_glue.sh reads these
  sed -i "$expr" "$dir/$file"
  if cmp -s "$ROOT/$file" "$dir/$file"; then
    printf 'BROKEN  %-48s the mutation did not apply; update verify/mutate.sh\n' "$name"
    return
  fi
  out=$(CBMC="${CBMC:-cbmc}" bash "$dir/verify/prove.sh" 2>&1); rc=$?
  if [ $rc -ne 0 ] && printf '%s\n' "$out" | grep -q "^FAIL  $proof "; then
    caught=$((caught+1))
    printf 'CAUGHT  %-48s by %s\n' "$name" "$proof"
  else
    printf 'MISSED  %-48s expected %s to fail (prove.sh exit %s)\n' "$name" "$proof" "$rc"
  fi
}

mutate "interlock permits up to limit + 1" core/sync.c \
  's/return now_us - r_est_us <= limit_us;/return now_us - r_est_us <= limit_us + 1u;/' \
  proof_interlock_exact
mutate "gate ignores lead-off" core/sync.c \
  's/^    if (g->leadoff)$/    if (0)/' \
  proof_gate_decision
mutate "saturation window off by one (> for >=)" core/sync.c \
  's/g->last_sat_n >= from/g->last_sat_n > from/' \
  proof_gate_decision
mutate "lockout not armed when lead-off clears" core/sync.c \
  's/g->remaining = g->lockout_beats;   \/\* signal is back/(void)0;   \/* signal is back/' \
  proof_gate_lockout_sequence
mutate "lockout counter allowed to go below zero" core/sync.c \
  's/else if (g->remaining > 0) {/else if (1) {/' \
  proof_gate_decision
mutate "detector refractory check removed" core/rdetect.c \
  's/^        if (rr < REFRACT)$/        if (0)/' \
  proof_detector_no_double_beat

echo "$caught of $n mutations caught"
[ "$caught" = "$n" ]
