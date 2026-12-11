# QNX, inheritance off, with the deadline check on (8 Dec 2026)

Same as `../20261208_qnx_therapy` (record 201, 300 s, 4 FIFO-40 hogs, driver at 10 on a
`_NTO_CHF_FIXED_PRIORITY` channel), plus `-K`: each request carries its window's end and
the driver refuses it once past. QEMU/KVM guest on WSL2: a virtual machine, not hardware.
Counts and pass/fail only (see the README's note on the QNX licence).

Result: unchanged. 0 shocks, 0 late, 0 refused; syncd stayed blocked in its first request
until the load stopped, and saw 9 of 439 beats. The check has nothing to refuse here: the
one request was never delivered to the starved driver, and no other request could be sent.
On QNX the check does not fix an inversion. It guards against a stale request reaching the
driver some other way. Inheritance is the mitigation for this hazard.
