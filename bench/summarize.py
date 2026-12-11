"""Summarise otb_sync JSON results into a Markdown table (stdout and <dir>/SUMMARY.md).

Counts, pass/fail and the time from the R wave to our shock only: no OS timer or scheduling
figures (the organisers' guidance on the QNX licence, see the README).

Usage: python3 bench/summarize.py results/<run-dir>
"""
import glob
import json
import os
import sys


def main() -> int:
    d = sys.argv[1]
    rows = []
    envs = set()
    for p in sorted(glob.glob(os.path.join(d, "*.json"))):
        with open(p, encoding="utf8") as f:
            j = json.load(f)
        envs.add(j.get("environment", "unlabelled"))
        v = j["verdicts"]
        rows.append(
            f"| {j['record']} | {j['policy']} | {j['hogs']} | {j['true_beats']} | "
            f"**{j['shockable_pct']:.2f}%** | {j['shock_delay']['p50_us'] / 1000:.1f} | "
            f"{j['shock_delay']['max_us'] / 1000:.1f} | {j['inhibited']} | {j['escapes']} | "
            f"{v['LATE']}/{v['VULNERABLE']}/{v['EARLY']}/{v['SPURIOUS']} |"
        )
    out = ["Environment: " + "; ".join(sorted(envs)), "",
           "| record | policy | hogs | beats | shocked within window | median time to shock (ms) | max (ms) "
           "| interlock skips | escapes | late/vuln/early/spurious |",
           "|---|---|---:|---:|---:|---:|---:|---:|---:|---|"] + rows
    text = "\n".join(out) + "\n"
    print(text)
    with open(os.path.join(d, "SUMMARY.md"), "w", encoding="utf8", newline="\n") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
