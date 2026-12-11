#!/usr/bin/env python3
"""Prefix each line of stdin with the host wall clock: "<seconds> <line>". Also echoes it.

    bash image/demo.sh --auto | python3 tools/stamp_lines.py demo.log
"""
import sys
import time

with open(sys.argv[1], "w", encoding="utf-8") as f:
    for line in sys.stdin:
        f.write(f"{time.time():.4f} {line}")
        f.flush()
        sys.stdout.write(line)
        sys.stdout.flush()
