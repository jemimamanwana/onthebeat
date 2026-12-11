Environment: QNX SDP 8.0 quick-start image, QEMU 8.2.2 KVM guest (4 vCPU, 2 GB) on WSL2 (Hyper-V), 12th Gen Intel i7-1255U laptop, SCHED_FIFO as root, all 4 vCPUs - nested VM timing, not hardware; clock period 1000000 ns

| record | policy | hogs | beats | shocked within window | median time to shock (ms) | max (ms) | interlock skips | escapes | late/vuln/early/spurious |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| 201 | fifo | 4 | 9 | **0.00%** | 0.0 | 0.0 | 8 | 0 | 0/0/0/0 |
| 201 | fifo | 4 | 439 | **99.77%** | 3.5 | 8.5 | 0 | 0 | 0/0/0/0 |
