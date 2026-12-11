#!/bin/sh
# Runs ON the QNX target: every codelab command, in the order docs/codelab/README.md gives
# them, so the expected-output blocks there are real captured output.
#
#   bash image/otb_ssh.sh 'sh -s' < image/target/codelab_capture.sh > capture.txt 2>&1
#
# Expects build/codelab-x86_64/* copied to ~/otb/codelab (README step 0). Each command is
# echoed with a "$ " prompt first, the way it looks in an interactive shell. The stock
# quick-start image lets qnxuser sudo without a password; the sudo -S line below only
# matters on an image that asks for one (password qnxuser).
cd ~/otb/codelab || exit 1
run() { echo "\$ $*"; eval "$*"; }
echo qnxuser | sudo -S -p '' true            # cache the sudo credential for this session
sudo slay -f supervisor 2>/dev/null; sleep 1 # a quiet machine if On the Beat is running

echo "### env"; uname -a; pidin info | head -2
echo "### step 1"
run "./step1_pulse"
run "sudo on -p 50f ./step1_pulse"
run "use on | grep -- '-p prio'"
echo "### step 1 under load"
run 'for i in 1 2 3 4; do (while :; do :; done) & done'; sleep 1
run "./step1_pulse"
run "sudo on -p 50f ./step1_pulse"
run 'kill $(jobs -p)'; sleep 1

echo "### step 2"
run "./step2_shm writer &"; W=$!; sleep 0.5
run "./step2_shm reader"
echo '$ ./step2_shm reader-write'; ./step2_shm reader-write; st=$?
echo '$ echo $?'; echo $st
echo "### step 2 try-it: two readers at once"
run "./step2_shm reader & ./step2_shm reader; wait %2"

echo "### step 3"
run "sudo true"
run "sudo ./step3_resmgr &"; sleep 1
run "ls -l /dev/cl/latest"
run "cat /dev/cl/latest"
run 'echo "patient 7" > /dev/cl/latest'
run "cat /dev/cl/latest"
run "sleep 1; cat /dev/cl/latest"
run "sudo slay step3_resmgr"
run "slay step2_shm"
sleep 1

echo "### step 4"
run "sudo true"
run "sudo ./step4_supervisor ./step2_shm writer &"; sleep 1
run "sudo slay -s KILL step2_shm"; sleep 1
run "sudo slay -s KILL step2_shm"; sleep 1
echo "### step 4 try-it: a polite stop"
run "sudo slay -s TERM step2_shm"; sleep 1
run "sudo slay step4_supervisor"
run "sudo slay step2_shm"
sleep 1

echo "### step 5"
run "sudo ./step5_inherit pi"
run "sudo ./step5_inherit fixed"
