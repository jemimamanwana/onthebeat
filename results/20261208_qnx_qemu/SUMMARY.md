Environment: QNX SDP 8.0 quick-start image, QEMU 8.2.2 KVM guest (4 vCPU, 2 GB) on WSL2 (Hyper-V), 12th Gen Intel i7-1255U laptop, SCHED_FIFO as root, all 4 vCPUs - nested VM timing, not hardware; clock period 1000000 ns

| record | policy | hogs | beats | shocked within window | median time to shock (ms) | max (ms) | interlock skips | escapes | late/vuln/early/spurious |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| 100 | fifo | 0 | 368 | **100.00%** | 9.1 | 12.3 | 0 | 0 | 0/0/0/0 |
| 100 | fifo | 4 | 368 | **100.00%** | 9.1 | 12.1 | 0 | 0 | 0/0/0/0 |
| 201 | fifo | 0 | 439 | **99.77%** | 3.8 | 9.0 | 0 | 0 | 0/0/0/0 |
| 201 | fifo | 4 | 439 | **99.77%** | 3.5 | 12.8 | 0 | 0 | 0/0/0/0 |
