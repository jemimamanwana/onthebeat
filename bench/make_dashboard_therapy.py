"""Write the QNX therapyd runs (otb_sync -T) to dashboard/bench.json, under "therapy".

  python3 bench/make_dashboard_therapy.py \
      "QNX 8.0, inheritance on=results/20261208_qnx_therapy/201_fifo_h4_tick1000000_Tpi.json" \
      "QNX 8.0, inheritance off (fixed priority)=results/20261208_qnx_therapy/201_fifo_h4_tick1000000_Tfixed.json" ...

Beats are the annotated beats of the run (not only the ones the timing thread got to see),
so a run whose sender was blocked counts every beat it never looked at as "no shock".
Counts and the time from the R wave to our shock only: no OS timing, and QNX runs only
(the organisers' guidance on the QNX licence, see the README). Copy the result to
docs/replay/bench.json too.
"""
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def entry(spec: str) -> dict:
    label, path = spec.split("=", 1)
    with open(path, encoding="utf8") as f:
        j = json.load(f)
    v = j["verdicts"]
    beats = j.get("annotated_beats", j["true_beats"])
    on, late, vuln = v["ON_BEAT"], v["LATE"], v["VULNERABLE"]
    shocked = on + late + vuln + v["EARLY"]
    return {
        "label": label,
        "mode": j["therapy"]["mode"],
        "driver": j["therapy"]["driver"],
        "env": j["environment"],
        "beats": beats,
        "on_beat": on,
        "late": late,
        "vulnerable": vuln,
        "no_shock": beats - shocked,
        "p50_ms": j["shock_delay"]["p50_us"] / 1000 if shocked else None,
        "max_ms": j["shock_delay"]["max_us"] / 1000 if shocked else None,
        "samples_lost": j.get("samples_lost", 0),
        "acted_after_run": j["therapy"]["acted_after_run"],
        "source": os.path.relpath(path, ROOT).replace(os.sep, "/"),
    }


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    dst = os.path.join(ROOT, "dashboard", "bench.json")
    out = {"therapy": [entry(a) for a in sys.argv[1:]]}
    with open(dst, "w", encoding="utf8", newline="\n") as f:
        json.dump(out, f, indent=1)
        f.write("\n")
    for r in out["therapy"]:
        print(f"{r['label']}: {r['on_beat']}/{r['beats']} on the beat, late {r['late']}, "
              f"danger window {r['vulnerable']}, no shock {r['no_shock']}  ({r['source']})")
    print("wrote", os.path.relpath(dst, ROOT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
