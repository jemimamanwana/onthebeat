#!/usr/bin/env python3
"""Extract therapyd's priority around each FIRE message from QNX kernel traces.

    # on the target (root), load on, therapyd pinned (supervisor -c 0xE):
    on -p 50f tracelogger -w -n 0 -s 3 -f /tmp/otb_pi_on.kev
    # on the host, with the SDP:
    traceprinter -f otb_pi_on.kev > otb_pi_on.txt
    python3 tools/trace_inheritance.py on=otb_pi_on.txt off=otb_pi_off.txt \\
        --json summary.json --svg docs/img/inheritance-trace.svg

Inputs are traceprinter text output (plain or .gz), so the extraction can be re-run without
the SDP. tracelogger must use wide mode (-w): only then do thread events carry the priority.

For every message sent to therapyd (COMM SND_MESSAGE whose pid is therapyd's) it reports:
the sender (the thread running on that CPU), the therapyd thread made READY and its priority
at that moment, whether and at what priority that thread then RUNS, what it preempted on its
CPU, its priority when it is back in RECEIVE, whether the sender got a reply, and the order in
which threads ran on therapyd's CPU after the send. If the thread never runs before the trace
ends, it reports that, and which threads held therapyd's CPU meanwhile.

The output (report, --json, --svg) holds event order and priorities only, never times: the
organisers' guidance on the QNX licence is that timing of QNX itself is not published. The
event timestamps are used internally, to put the events in order. Standard library only.
"""
import argparse
import gzip
import json
import re
import sys

EV = re.compile(r"^t:0x([0-9a-f]+) CPU:(\d+) (\w+)\s*:(\w+)\s*(.*)$")
KV = re.compile(r"(\w+):(\S+)")


def opener(path):
    return gzip.open(path, "rt", encoding="utf-8", errors="replace") if path.endswith(".gz") else open(path, encoding="utf-8", errors="replace")


def parse(path):
    """Yield events as dicts: t (cycles), cpu, cls, ev, kv (dict). Multi-line events are merged."""
    cps, cur, events = None, None, []
    with opener(path) as f:
        for line in f:
            if line.startswith("TRACE_CYCLES_PER_SEC::") or "TRACE_CYCLES_PER_SEC::" in line:
                cps = int(line.split("::")[1])
                continue
            m = EV.match(line)
            if m:
                cur = {"t": int(m.group(1), 16), "cpu": int(m.group(2)), "cls": m.group(3), "ev": m.group(4),
                       "kv": dict(KV.findall(m.group(5)))}
                events.append(cur)
            elif cur is not None and line.startswith(" ") and ":" in line:
                cur["kv"].update(KV.findall(line))
    if not cps:
        raise SystemExit(f"{path}: no TRACE_CYCLES_PER_SEC header (is this traceprinter output?)")
    return cps, events


def analyse(path):
    _, evs = parse(path)
    names = {}
    for e in evs:
        if e["ev"] == "PROCCREATE_NAME" and "pid" in e["kv"]:
            names[e["kv"]["pid"]] = e["kv"].get("name", "?")
    pid_of = {v.lstrip("./").split("/")[-1]: k for k, v in names.items()}
    th, sy = pid_of.get("therapyd"), pid_of.get("syncd")
    if not th:
        raise SystemExit(f"{path}: therapyd not found in the trace's process names")
    who = lambda pid: names.get(pid, "kernel" if pid == "1" else pid).lstrip("./")  # noqa: E731

    running = {}                                   # cpu -> (pid, tid, prio)
    run_segments = {}                              # cpu -> [(event index, pid, tid, prio)]
    fires, open_fire = [], {}
    for n, e in enumerate(evs):
        k, ev = e["kv"], e["ev"]
        if e["cls"] == "THREAD" and ev == "THRUNNING":
            cur = (k.get("pid"), k.get("tid"), int(k.get("priority", -1)))
            if cur[0] == "1" and cur[2] > 63:       # interrupt-handling kernel thread: not a scheduling decision
                continue
            running[e["cpu"]] = cur
            run_segments.setdefault(e["cpu"], []).append((n, *cur))
        if e["cls"] == "COMM" and ev == "SND_MESSAGE" and k.get("pid") == th:
            snd = running.get(e["cpu"], ("?", "?", -1))
            f = {"_sent": n, "sender": who(snd[0]), "sender_prio": snd[2], "sender_cpu": e["cpu"],
                 "tid": None, "ready_prio": None, "ran": False, "run_prio": None, "run_cpu": None,
                 "preempted": None, "prio_while_waiting": None, "reply_to_sender": False, "_back": None}
            fires.append(f)
            open_fire["pending"] = f
            continue
        if e["cls"] == "THREAD" and k.get("pid") == th:
            tid, prio = k.get("tid"), int(k.get("priority", -1))
            f = open_fire.get("pending")
            if f and f["tid"] is None and ev == "THREADY":
                f["tid"], f["ready_prio"] = tid, prio
                open_fire[tid] = f
                open_fire.pop("pending")
            elif tid in open_fire and ev == "THRUNNING" and not open_fire[tid]["ran"]:
                f = open_fire[tid]
                segs = run_segments.get(e["cpu"], [])
                prev = segs[-2] if len(segs) >= 2 else None
                f.update(ran=True, run_prio=prio, run_cpu=e["cpu"],
                         preempted=(f"{who(prev[1])} (priority {prev[3]})" if prev else None))
            elif tid in open_fire and ev == "THRECEIVE" and open_fire[tid]["ran"]:
                open_fire[tid]["prio_while_waiting"] = prio
                open_fire[tid]["_back"] = n
                open_fire.pop(tid)
        if e["cls"] == "COMM" and ev == "REPLY_MESSAGE" and sy and k.get("pid") == sy:
            for f in reversed(fires):
                if f["ran"] and not f["reply_to_sender"]:
                    f["reply_to_sender"] = True
                    break
    th_cpu = next((f["run_cpu"] for f in fires if f["run_cpu"] is not None), 1)
    segs = run_segments.get(th_cpu, [])
    for f in fires:
        # what ran on therapyd's CPU, in order, from the send: until the load is back after
        # therapyd went back to RECEIVE, or to the end of the trace if therapyd never ran
        seq = []
        at_send = [s for s in segs if s[0] <= f["_sent"]]
        for s in ([at_send[-1]] if at_send else []) + [s for s in segs if s[0] > f["_sent"]]:
            lab = f"{who(s[1])} ({s[3]})"
            if not seq or seq[-1] != lab:
                seq.append(lab)
            if f["_back"] is not None and s[0] > f["_back"] and who(s[1]) == "hog":
                break
        f["cpu_sequence"] = seq
        if not f["ran"]:
            f["cpu_holders"] = sorted({x for x in seq})
        del f["_sent"], f["_back"]
    return {"therapyd_pid": th, "syncd_pid": sy, "therapyd_cpu": th_cpu, "fires": fires}


def report(label, r):
    print(f"== {label}: therapyd pid {r['therapyd_pid']}, CPU {r['therapyd_cpu']}")
    for i, f in enumerate(r["fires"]):
        print(f"  FIRE {i + 1} from {f['sender']} (priority {f['sender_prio']}, CPU {f['sender_cpu']})"
              f" -> therapyd thread {f['tid']} READY at priority {f['ready_prio']}")
        if f["ran"]:
            print(f"     RUNNING at priority {f['run_prio']} on CPU {f['run_cpu']}, preempting {f['preempted']};"
                  f" back to RECEIVE (priority while waiting: {f['prio_while_waiting']});"
                  f" reply to the sender: {'yes' if f['reply_to_sender'] else 'no'}")
        else:
            print(f"     never RUNNING before the end of the trace. CPU {r['therapyd_cpu']} meanwhile ran only: "
                  + ", ".join(f["cpu_holders"]))
        print(f"     CPU {r['therapyd_cpu']} from the send on: " + " -> ".join(f["cpu_sequence"]))


# ---------------------------------------------------------------- figure

def svg(on, off, out):
    """Event order, not time: one equal-width step per thread that ran on therapyd's CPU."""
    W, H = 980, 500
    C_TH, C_HOG, C_OTHER, C_BAD = "#1d4ed8", "#9ca3af", "#6b7280", "#9f1239"
    f_on = next(f for f in on["fires"] if f["ran"])
    f_off = next((f for f in off["fires"] if not f["ran"]), None)
    cpu = on["therapyd_cpu"]
    desc = (f"QNX 8.0 kernel trace (tracelogger), priority-40 load on therapyd's CPU, shown as the order of events, "
            f"not to scale in time. With inheritance on, a FIRE message from syncd made therapyd ready at priority "
            f"{f_on['ready_prio']}; the next thread to run on CPU {cpu} was therapyd at priority {f_on['run_prio']}, "
            f"preempting {f_on['preempted']}, and it replied. ")
    if f_off:
        desc += (f"With inheritance off, the FIRE message made therapyd's other thread ready at priority "
                 f"{f_off['ready_prio']}; it never ran before the trace ended, while "
                 f"{' and '.join(f_off['cpu_holders'])} held its CPU.")
    p = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" role="img" aria-labelledby="t d" '
         'font-family="system-ui,-apple-system,\'Segoe UI\',Roboto,Arial,sans-serif">',
         '<title id="t">Kernel trace: therapyd\'s priority around a FIRE message, inheritance on vs off</title>',
         f'<desc id="d">{desc}</desc>',
         f'<rect x="0.5" y="0.5" width="{W - 1}" height="{H - 1}" rx="14" fill="#fff" stroke="#d6d9de"/>',
         '<text x="28" y="38" font-size="19" font-weight="700" fill="#111827">Kernel trace: what runs on therapyd\'s CPU after a FIRE message</text>',
         '<text x="28" y="60" font-size="13" fill="#4b5563">QNX 8.0 <tspan font-family="ui-monospace,Consolas,monospace">tracelogger -w</tspan>, '
         f'priority-40 load on the same CPU. Height = priority of the thread running on CPU {cpu}. '
         'Order of events, not to scale in time.</text>']

    def colour(lab):
        return C_TH if lab.startswith("therapyd") else C_HOG if lab.startswith("hog") else C_OTHER

    BW, X0, PW, PH = 150, 70, 880, 100

    def box(q, x, wd, lab, sy, y0, caption=None):
        pr = int(lab.rsplit("(", 1)[1].rstrip(")"))
        col = colour(lab)
        q.append(f'<rect x="{x:.1f}" y="{sy(pr):.1f}" width="{wd - 3:.1f}" height="{y0 + PH - sy(pr):.1f}" fill="{col}" '
                 f'opacity="{0.9 if col == C_TH else 0.55}"/>'
                 f'<text x="{x + (wd - 3) / 2:.1f}" y="{y0 + PH + 15}" font-size="11" text-anchor="middle" fill="#374151">'
                 f'{caption or lab}</text>')

    def panel(y0, f, title):
        """Box 0: what ran when the FIRE was sent; then, after the dashed line, what ran next, in order."""
        sy = lambda pr: y0 + PH - pr / 63 * PH             # noqa: E731
        q = [f'<text x="{X0}" y="{y0 - 34}" font-size="14" font-weight="700" fill="#111827">{title}</text>']
        for pr in (62, 40, 10):
            q.append(f'<line x1="{X0}" x2="{X0 + PW}" y1="{sy(pr):.1f}" y2="{sy(pr):.1f}" stroke="#e5e7eb"/>'
                     f'<text x="{X0 - 6}" y="{sy(pr) + 4:.1f}" font-size="11" text-anchor="end" fill="#6b7280">{pr}</text>')
        q.append(f'<line x1="{X0}" x2="{X0 + PW}" y1="{y0 + PH}" y2="{y0 + PH}" stroke="#9ca3af"/>')
        seq = f["cpu_sequence"]
        box(q, X0, BW, seq[0], sy, y0)
        fire_x = X0 + BW + 4
        x = fire_x + 6
        if f["ran"]:
            for lab in seq[1:]:
                box(q, x, BW, lab, sy, y0)
                x += BW
        else:                                             # the same thread keeps the CPU to the end
            box(q, x, X0 + PW - x, seq[-1], sy, y0, caption=f"{seq[-1]}, to the end of the trace")
        q.append(f'<line x1="{fire_x:.1f}" x2="{fire_x:.1f}" y1="{y0 - 4}" y2="{y0 + PH}" stroke="#111827" stroke-dasharray="3 3"/>'
                 f'<text x="{fire_x - 6:.1f}" y="{y0 - 10}" font-size="11" text-anchor="end" fill="#111827">FIRE sent by {f["sender"]} '
                 f'({f["sender_prio"]}, CPU {f["sender_cpu"]}) &#8594;</text>')
        return "".join(q), sy, x

    s_on, sy_on, x_end = panel(136, f_on, "Inheritance on (default channel)")
    p.append(s_on)
    p.append(f'<text x="{x_end + 12:.1f}" y="{sy_on(62) + 12:.1f}" font-size="12" font-weight="700" fill="{C_TH}">'
             f'therapyd runs at {f_on["run_prio"]},</text>'
             f'<text x="{x_end + 12:.1f}" y="{sy_on(62) + 28:.1f}" font-size="12" font-weight="700" fill="{C_TH}">'
             'above the load, then replies</text>')
    if f_off:
        s_off, sy_off, _ = panel(330, f_off, "Inheritance off (_NTO_CHF_FIXED_PRIORITY channel)")
        p.append(s_off)
        fx = X0 + BW + 4
        p.append(f'<line x1="{fx:.1f}" x2="{X0 + PW:.1f}" y1="{sy_off(f_off["ready_prio"]):.1f}" '
                 f'y2="{sy_off(f_off["ready_prio"]):.1f}" stroke="{C_BAD}" stroke-width="3" stroke-dasharray="7 4"/>'
                 f'<text x="{fx + 10:.1f}" y="{sy_off(f_off["ready_prio"]) - 7:.1f}" font-size="12" font-weight="700" '
                 f'fill="{C_BAD}">therapyd READY at {f_off["ready_prio"]} until the end of the trace: never runs</text>')
    lx = 70
    for col, lab in ((C_TH, "therapyd running"), (C_HOG, "hog (CPU load) running"), (C_OTHER, "other (syncd taking the reply)")):
        p.append(f'<rect x="{lx}" y="{H - 30}" width="12" height="12" fill="{col}" opacity="{0.9 if col == C_TH else 0.55}"/>'
                 f'<text x="{lx + 18}" y="{H - 20}" font-size="12" fill="#374151">{lab}</text>')
        lx += 18 + 8 * len(lab) + 24
    p.append(f'<text x="{W - 20}" y="{H - 20}" font-size="11" text-anchor="end" fill="#6b7280">QEMU/KVM guest</text>')
    p.append("</svg>")
    with open(out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(p) + "\n")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("traces", nargs="+", help="label=traceprinter_output[.gz]")
    ap.add_argument("--json")
    ap.add_argument("--svg")
    a = ap.parse_args()
    res = {}
    for spec in a.traces:
        label, _, path = spec.partition("=")
        res[label] = analyse(path)
        report(label, res[label])
    if a.json:
        with open(a.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(res, f, indent=1)
    if a.svg:
        if "on" not in res or "off" not in res:
            print("--svg needs traces labelled on= and off=", file=sys.stderr)
            return 1
        svg(res["on"], res["off"], a.svg)
    return 0


if __name__ == "__main__":
    sys.exit(main())
