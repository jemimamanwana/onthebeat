#!/usr/bin/env bash
# Proof 2 in verify/sync_proofs.c models three lines of QNX glue that CBMC cannot compile
# against the QNX headers. This check fails if any of them changes, so the proof's model
# and the shipped code cannot drift apart unnoticed. It only reads the files.
set -uo pipefail
cd "$(dirname "$0")/.."
ok=1
need() {  # need FILE FIXED-STRING WHAT
  if grep -qF -- "$2" "$1"; then printf 'glue  %-24s %s\n' "$1" "$3"
  else printf 'GLUE CHANGED  %s: expected \"%s\" (%s); update verify/sync_proofs.c proof 2\n' "$1" "$2" "$3"; ok=0; fi
}
need targets/qnx/syncd.c "if (sync_interlock_permit(r_est / 1000u, before / 1000u, limit_us))" "interlock call"
need targets/qnx/syncd.c "th_fire(ch, seq, r_est, r_est + limit_us * 1000u, &edge)" "deadline = R estimate + limit"
need targets/qnx/syncd.c "const uint64_t limit_us = st->limit_us;" "limit from state"
need targets/qnx/common.h "uint32_t limit_us;" "limit is a uint32_t"
need targets/qnx/therapyd.c "uint32_t stale = t > req.deadline_ns;" "stale check"
[ "$ok" = 1 ]
