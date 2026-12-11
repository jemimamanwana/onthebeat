#!/usr/bin/env bash
# The whole demo in one command (run in WSL/Linux, from anywhere in the repo):
#
#   bash image/demo.sh            boot the guest if needed, start everything on record 201,
#                                 then one scene per Enter press
#   bash image/demo.sh --auto     same, no key presses (each scene runs for its window)
#   bash image/demo.sh --deploy   build and copy the QNX binaries first (needs the SDP)
#
# Scenes, all while the shock timer runs in Sync mode on record 201 (atrial fibrillation):
#   1. load 3 of the 4 CPUs with real-time hogs (priority 40, above the AI and the dashboard)
#   2. crash the AI (it segfaults; the supervisor restarts it)
#   3. hang the AI (it stops its heartbeat; the supervisor kills and restarts it)
#   4. priority inheritance off, under the load: therapyd (the priority-10 shock driver) stays
#      at 10 and the shocks stop; the load goes off, then inheritance back on
#   5. kill therapyd (kill -9); the supervisor restarts it
#   6. kill the network stack (io-sock) from the serial console; the supervisor restores it
#   7. results: every scene's beats and shocks, and pass/fail for each recovery
#
# The supervisor runs with -c 0xE: therapyd on CPU 1, one hog on each of CPUs 1-3, CPU 0 free for
# the dashboard and ssh. Without that, therapyd would simply run on the free CPU.
#
# The dashboard is at http://127.0.0.1:8080/ the whole time. Everything runs in a QEMU/KVM
# guest, not on hardware. Following the organisers' guidance on the QNX licence, the demo
# prints counts, pass/fail and timings of our own software only: no timing of QNX itself.
set -uo pipefail
cd "$(dirname "$0")/.."
AUTO=0; DEPLOY=0
for a in "$@"; do
  case "$a" in
    --auto) AUTO=1 ;;
    --deploy) DEPLOY=1 ;;
    *) sed -n '2,24p' "$0"; exit 1 ;;
  esac
done
WEB=http://127.0.0.1:${WEB_PORT:-8080}
SSH=(bash image/otb_ssh.sh -o BatchMode=yes)
CON=(python3 tools/qnx_console.py --timeout 60)
STARTED_QEMU=""
B=$'\e[1m'; D=$'\e[2m'; N=$'\e[0m'
[ -t 1 ] || { B=""; D=""; N=""; }

say()   { printf '\n%s== %s ==%s\n' "$B" "$*" "$N"; }
note()  { printf '%s%s%s\n' "$D" "$*" "$N"; }
pause() {
  if [ "$AUTO" = 1 ]; then return; fi
  printf '\n%s[Enter] %s%s ' "$B" "$1" "$N"; read -r _
}
ssh_ok() { "${SSH[@]}" -o ConnectTimeout=5 true 2>/dev/null; }
post()   { curl -s -m 5 -X POST "$WEB$1" >/dev/null || echo "  (POST $1 failed)"; }

# Counters from /dev/beat/sync as "beats on_beat late vulnerable early spurious missed skipped escapes"
counters() {
  "${SSH[@]}" 'sed -n 2p /dev/beat/sync; sed -n "s/^verdicts: //p" /dev/beat/sync' 2>/dev/null | awk '
    NR==1 { for (i=1;i<=NF;i++) { if ($i=="beats") b=$(i+1); if ($i=="interlock") s=$(i+1); if ($i=="escapes") e=$(i+1) } }
    NR==2 { for (i=1;i<NF;i+=2) v[$i]=$(i+1) }
    END   { if (b=="") exit 1; print b, v["ON_BEAT"]+0, v["LATE"]+0, v["VULNERABLE"]+0, v["EARLY"]+0, v["SPURIOUS"]+0, v["MISSED"]+0, s+0, e+0 }'
}
declare -A SNAP
snap() { SNAP[$1]=$(counters) || SNAP[$1]=""; }
ROWS=()
row() {   # row "scene" before_snap after_snap "what recovered"
  local a=${SNAP[$2]} b=${SNAP[$3]}
  if [ -z "$a" ] || [ -z "$b" ]; then ROWS+=("$(printf '%-30s %s' "$1" "(counters unavailable)")"); return; fi
  ROWS+=("$(echo "$a $b" | awk -v n="$1" -v r="$4" '{
    on=$11-$2; late=($12-$3)+($13-$4); miss=$16-$7
    printf "%-30s %6d %8d %5d %8d %7d %7d   %s", n, on+late+miss, on, late, $17-$8, miss, $18-$9, r }')")
}
live() {  # live SECONDS: one status line every 2 s
  local end=$(( $(date +%s) + $1 ))
  while [ "$(date +%s)" -lt "$end" ]; do
    "${SSH[@]}" 'printf "  hr %s bpm   " "$(cat /dev/beat/hr)"; sed -n 2p /dev/beat/sync; sed -n "s/^verdicts: /  /p" /dev/beat/sync' 2>/dev/null \
      | tr -s ' ' | paste -sd' ' | cut -c1-150
    sleep 2
  done
}
health_line() { "${SSH[@]}" "awk '\$1==\"$1\"' /dev/beat/health" 2>/dev/null; }
# pass/fail: was the replacement running within 100 ms (the AI's heartbeat period)?
in_time() { health_line "$1" | awk '{print ($(NF-1)/1000 < 100) ? "within 100 ms: pass" : "within 100 ms: FAIL"}'; }

cleanup() {
  curl -s -m 2 -X POST "$WEB/chaos/hog-off" >/dev/null 2>&1
  if [ -n "$STARTED_QEMU" ]; then
    if [ "$AUTO" = 0 ]; then printf '\nThe guest is still running (dashboard %s). [Enter] stops it. ' "$WEB"; read -r _; fi
    bash image/run_qemu.sh stop
  fi
}
trap cleanup EXIT

# ---------------------------------------------------------------- boot
say "0. Boot QNX 8.0 and start the system"
if ssh_ok; then
  note "guest already up (ssh on 127.0.0.1:${SSH_PORT:-2222})"
else
  if ! pgrep -f "qemu-system-x86_64.*$HOME/otb-qemu" >/dev/null; then
    # foreground QEMU held open by this script: WSL stops a daemonized one when it goes idle
    bash image/run_qemu.sh fg > "${OTB_VM:-$HOME/otb-qemu}/demo-qemu.log" 2>&1 &
    STARTED_QEMU=$!
    note "QEMU started (log ${OTB_VM:-$HOME/otb-qemu}/demo-qemu.log); waiting for the QNX shell on the serial console"
  fi
  "${CON[@]}" --wait-boot 240 'uname -sr' || { echo "the guest did not boot"; exit 1; }
  for i in $(seq 1 30); do ssh_ok && break; sleep 2; done
  ssh_ok || bash image/setup_ssh.sh || { echo "ssh to the guest failed"; exit 1; }
fi
if [ "$DEPLOY" = 1 ] || ! "${SSH[@]}" 'test -x otb/supervisor -a -f otb/data/201.ecg' 2>/dev/null; then
  note "building and deploying the QNX binaries"
  # shellcheck disable=SC1090
  source ~/qnx800/qnxsdp-env.sh >/dev/null && make -s qnx && make -s posix-qnx && bash image/deploy.sh \
    || { echo "build/deploy failed"; exit 1; }
fi
"${SSH[@]}" 'cd otb; echo qnxuser | sudo -S -p "" slay -f supervisor 2>/dev/null; sleep 1
  echo qnxuser | sudo -S -p "" sh -c "nohup ./supervisor -N -c 0xE -r $HOME/otb/data/201 -E \"QEMU/KVM guest, 4 vCPUs\" > $HOME/otb/sup.log 2>&1 &"' \
  || { echo "could not start the supervisor"; exit 1; }
for i in $(seq 1 30); do curl -s -m 1 -o /dev/null "$WEB/" && break; sleep 1; done
sleep 8
note "QNX $("${SSH[@]}" 'uname -r'), 4 vCPUs. Supervisor (priority 63) started vitalsd, therapyd, syncd,"
note "guardian, ecg_src, ai_analyst and the gateway, and guards io-sock (-N). Record 201, Sync mode."
note "therapyd (priority 10) owns the shock output; syncd (62) fires it with a QNX message."
echo "Dashboard: $WEB/"
snap s0
live 10
snap s1
row "baseline, no load" s0 s1 "-"

# ---------------------------------------------------------------- load
pause "Scene 1: load 3 of the 4 CPUs"
say "1. Load: 3 real-time hogs at priority 40 (above the AI and the dashboard)"
note "Same as the dashboard's 'load the CPUs' button. The safety path runs at 50-62."
post /chaos/hog-on
live 20
snap s2
row "3 CPUs at 100% (priority 40)" s1 s2 "-"
note "The hogs stay on for the AI scenes."

# ---------------------------------------------------------------- AI crash
pause "Scene 2: crash the AI"
say "2. Crash the AI (it dereferences NULL)"
before=$(health_line ai_analyst | awk '{print $3}')
post /chaos/ai-crash
sleep 3
health_line ai_analyst | awk '{printf "  ai_analyst pid %s, restarts %s, last exit %s %s\n", $2, $3, $5, $6}'
crash_rec=$(in_time ai_analyst)
live 8
snap s3
[ "$(health_line ai_analyst | awk '{print $3}')" -gt "${before:-0}" ] 2>/dev/null || note "  (no new restart recorded)"
row "AI crashed (SIGSEGV)" s2 s3 "AI restarted, $crash_rec"

# ---------------------------------------------------------------- AI hang
pause "Scene 3: hang the AI"
say "3. Hang the AI (it spins and stops its heartbeat)"
note "The supervisor expects a heartbeat every 100 ms and kills the AI after 300 ms of silence."
hb_before=$(health_line ai_analyst | awk '{print $4}')
post /chaos/ai-hang
sleep 3
health_line ai_analyst | awk '{printf "  ai_analyst pid %s, restarts %s, heartbeat kills %s\n", $2, $3, $4}'
hang_rec=$(in_time ai_analyst)
hb_after=$(health_line ai_analyst | awk '{print $4}')
[ "${hb_after:-0}" -gt "${hb_before:-0}" ] 2>/dev/null && hang_kill="hang detected by the watchdog" || hang_kill="FAIL: no watchdog kill recorded"
echo "  $hang_kill, AI restarted, $hang_rec"
live 8
snap s4
row "AI hung (heartbeat lost)" s3 s4 "$hang_kill, AI restarted"

# ---------------------------------------------------------------- priority inheritance off
th_line() { "${SSH[@]}" "grep -E '^  (inheritance|fixed) ' /dev/beat/sync" 2>/dev/null | sed 's/^ */  /; s/  *syncd blocked max.*$//'; }
pause "Scene 4: turn priority inheritance off, with the load still on"
say "4. Priority inheritance off: therapyd stays at priority 10, under the priority-40 load"
note "Same as the dashboard switch. syncd now sends each shock to therapyd's"
note "_NTO_CHF_FIXED_PRIORITY channel; nothing else changes."
post /therapy/pi-off
live 12
snap s5
th_line
row "inheritance OFF, under load" s4 s5 "syncd waits on a priority-10 driver"
note "The heart rate kept updating: guardian is a separate process and never waits on therapyd."
post /chaos/hog-off
note "Load off: therapyd gets the CPU, syncd is released."
sleep 3
post /therapy/pi-on
note "Inheritance back on."
live 6
snap s6
th_line
row "load off, inheritance on" s5 s6 "-"

# ---------------------------------------------------------------- kill therapyd
pause "Scene 5: kill the shock driver"
say "5. kill -9 therapyd (the process that owns the shock output)"
note "syncd's next MsgSend fails (ESRCH): that beat gets no shock, it is never fired late."
"${SSH[@]}" 'echo qnxuser | sudo -S -p "" slay -s KILL therapyd' >/dev/null 2>&1
sleep 3
health_line therapyd | awk '{printf "  therapyd pid %s, restarts %s, last exit %s %s\n", $2, $3, $5, $6}'
th_rec=$(in_time therapyd)
"${SSH[@]}" "sed -n 's/^therapyd: .*driver down/  requests that found therapyd down:/p' /dev/beat/sync" 2>/dev/null
live 6
snap s7
row "therapyd killed (SIGKILL)" s6 s7 "therapyd restarted, $th_rec"
sleep 1

# ---------------------------------------------------------------- io-sock
pause "Scene 6: kill the network stack from the serial console"
say "6. Kill io-sock, the QNX network stack, from the serial console"
note "SSH and this dashboard go through io-sock, so the kill is typed on the serial line."
snap s8
# Pass/fail only: the restart count must go up and the network must come back. (The host
# can't time the restore anyway: the console helper may only return after its timeout.)
sock_restarts() { health_line io-sock | awk '{print $3}'; }
before=$(sock_restarts)
"${CON[@]}" --timeout 15 'echo qnxuser | sudo -S -p "" slay -s KILL io-sock' >/dev/null \
  || note "  (the serial console did not confirm the command; checking whether the kill went through)"
printf "  waiting for the supervisor to restore the network"
after=""
for i in $(seq 1 60); do
  if ssh_ok; then
    after=$(sock_restarts)
    if [ -n "$after" ] && [ "$after" -gt "${before:-0}" ] 2>/dev/null \
       && health_line io-sock | grep -q ' up '; then break; fi
  fi
  printf "."; sleep 1
done
echo
"${SSH[@]}" "sed -n 's/^  \\(safety path meanwhile\\)/  \\1/p' /dev/beat/health" 2>/dev/null
if [ -n "$after" ] && [ "$after" -gt "${before:-0}" ] 2>/dev/null; then
  echo "  pass: io-sock restarted by the supervisor (restart count ${before:-?} -> $after), network back"
  net_rec="network restored by the supervisor"
else
  echo "  io-sock restart count did not change (${before:-?} -> ${after:-?}): the kill did not happen"
  net_rec="io-sock not killed"
fi
snap s9
row "io-sock killed (serial console)" s8 s9 "$net_rec"

# ---------------------------------------------------------------- results
pause "Scene 7: results"
say "7. Results (this run, QEMU/KVM guest)"
printf '%s%-30s %6s %8s %5s %8s %7s %7s   %s%s\n' "$B" "scene" "beats" "on beat" "late" "skipped" "missed*" "escapes" "recovery" "$N"
for r in "${ROWS[@]}"; do echo "$r"; done
note "beats = beats with a verdict (a beat still waiting for its shock is counted in the next row)."
note "late = LATE + VULNERABLE verdicts, judged against the true R from the annotations."
note "* missed: a true R that got no shock before the next R, with no interlock skip. Usually"
note "  the detector did not find that beat (record 201 is atrial fibrillation). After scene 4 it"
note "  is also the beats syncd never saw while it was stuck waiting on therapyd: no shock, not late."
echo
note "Measured in a QEMU/KVM guest, not on hardware. Counts and pass/fail only, per the"
note "organisers' guidance on the QNX licence (README)."
echo "Dashboard: $WEB/   Supervisor log: bash image/otb_ssh.sh 'cat otb/sup.log'"
