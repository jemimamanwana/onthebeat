#!/usr/bin/env bash
# Run every CBMC proof in verify/sync_proofs.c against the unchanged sources in core/.
#   bash verify/prove.sh                 (or: make verify)
#   CBMC=/path/to/cbmc bash verify/prove.sh
# Exit status 0 only if every proof passes, every proof's marked branches are reachable
# (no vacuous passes), and the glue check passes. One line per proof.
set -uo pipefail
cd "$(dirname "$0")/.."
CBMC=${CBMC:-cbmc}
TIMEOUT=${PROOF_TIMEOUT:-600}
command -v "$CBMC" >/dev/null || { echo "cbmc not found: sudo apt install cbmc (or set CBMC=...)"; exit 2; }
SRC=(verify/sync_proofs.c core/sync.c core/rdetect.c)
# Every __CPROVER_assert, plus: out-of-bounds access, bad pointer, division by zero, bad
# shift, incomplete loop unrolling, and (except in the detector proof) any arithmetic
# overflow, signed or unsigned, anywhere in the code under proof.
MEM=(--bounds-check --pointer-check --div-by-zero-check --undefined-shift-check
     --unwind 8 --unwinding-assertions)
ARITH=(--signed-overflow-check --unsigned-overflow-check)
# The detector proof leaves every filter value arbitrary (any int32), so its sums overflow
# for values no real signal produces; it proves a property of the sample counters, with the
# memory checks only. docs/VERIFICATION.md says what that does and does not cover.
# CBMC 6 turns signed-overflow checks on by default, so that proof has to switch them off
# explicitly there; CBMC 5 (Ubuntu's apt package) has them off unless asked.
NO_SIGNED=""
"$CBMC" --help 2>/dev/null | grep -q -- '--no-signed-overflow-check' && NO_SIGNED="--no-signed-overflow-check"
checks_for() { case "$1" in proof_detector_*) echo "${MEM[*]} $NO_SIGNED" ;; *) echo "${MEM[*]} ${ARITH[*]}" ;; esac; }
run() {  # run PROOF [extra cbmc args]
  local p=$1; shift
  # shellcheck disable=SC2046
  timeout "$TIMEOUT" "$CBMC" "${SRC[@]}" "$@" --function "$p" $(checks_for "$p") 2>&1
}
PROOFS=$(sed -n 's/^void \(proof_[a-z0-9_]*\)(void)$/\1/p' verify/sync_proofs.c)
fail=0; n=0
echo "CBMC $("$CBMC" --version | head -1)"
for p in $PROOFS; do
  n=$((n+1)); start=$(date +%s)
  out=$(run "$p"); rc=$?
  secs=$(( $(date +%s) - start ))
  asserts=$(printf '%s\n' "$out" | grep -c -E "^\[$p\.assertion\.[0-9]+\]")
  if [ $rc -eq 0 ] && printf '%s\n' "$out" | grep -q '^VERIFICATION SUCCESSFUL'; then
    printf 'PASS  %-32s %2s claims  %3ss\n' "$p" "$asserts" "$secs"
  else
    fail=$((fail+1))
    why=$(printf '%s\n' "$out" | grep -E '^\*\* [0-9]+ of [0-9]+ failed' | tail -1)
    [ $rc -eq 124 ] && why="timed out after ${TIMEOUT}s"
    printf 'FAIL  %-32s %s\n' "$p" "${why:-cbmc exit $rc}"
    printf '%s\n' "$out" | grep -E 'FAILURE|error:' | head -20 | sed 's/^/      /'
  fi
done
echo "$((n-fail)) of $n proofs passed"

# Vacuity pass: with -DOTB_REACH every REACH("...") marker in a proof becomes a failing
# assertion. Each must FAIL, i.e. be reachable under that proof's assumptions.
for p in $PROOFS; do
  out=$(run "$p" -DOTB_REACH)
  lines=$(printf '%s\n' "$out" | grep -E "^\[$p\.assertion\.[0-9]+\] .*REACH ")
  want=$(printf '%s\n' "$lines" | grep -c 'REACH ')
  got=$(printf '%s\n' "$lines" | grep -c ': FAILURE$')
  if [ "$want" -gt 0 ] && [ "$want" = "$got" ]; then
    printf 'REACH %-32s %s of %s marked branches reachable\n' "$p" "$got" "$want"
  else
    fail=$((fail+1))
    printf 'VACUOUS? %-29s %s of %s marked branches reachable\n' "$p" "$got" "$want"
    printf '%s\n' "$lines" | grep ': SUCCESS$' | sed 's/^/      unreachable: /'
  fi
done
bash verify/check_glue.sh || fail=$((fail+1))
[ "$fail" -eq 0 ] && echo "make verify: all proofs passed"
[ "$fail" -eq 0 ]
