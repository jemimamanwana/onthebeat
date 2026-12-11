/* On the Beat dashboard. Consumes the SSE stream described in docs/EVENTS.md. */
"use strict";

const FS = 360;
const MASK = (1 << 15) - 1;           // ~91 s of samples
const ADU_PER_MV = 200;
const LAG = 0.25 * FS;                // draw 250 ms behind the newest sample so batches look continuous
const HIST_LO = -40, HIST_HI = 160, HIST_BIN = 5;   // ms
const $ = (id) => document.getElementById(id);

const st = {
  buf: new Int16Array(MASK + 1),
  newest: -1,
  clock: null,                        // {idx, t}: display clock anchored to arrivals
  marks: [],                          // {idx, kind, text}
  hist: new Array((HIST_HI - HIST_LO) / HIST_BIN).fill(0),
  adv: { N: 0, S: 0, V: 0, F: 0, Q: 0 },
  advTotal: 0,
  alarms: new Set(),
  mode: "sync",
  source: null,
};

/* ---------- stream ---------- */
function connect() {
  const es = new EventSource("/events");
  es.addEventListener("hello", (e) => onHello(JSON.parse(e.data)));
  es.addEventListener("ecg", (e) => onEcg(JSON.parse(e.data)));
  es.addEventListener("beat", (e) => onBeat(JSON.parse(e.data)));
  es.addEventListener("truth", (e) => { const d = JSON.parse(e.data); mark(d.idx, "truth", d.sym); });
  es.addEventListener("shock", (e) => mark(JSON.parse(e.data).r_est_idx, "shock"));
  es.addEventListener("skip", (e) => mark(JSON.parse(e.data).r_est_idx, "skip"));
  es.addEventListener("gate", (e) => { const d = JSON.parse(e.data); mark(d.r_est_idx, "gate", GATE_TEXT[d.reason] || d.reason); });
  es.addEventListener("health", (e) => onHealth(JSON.parse(e.data)));
  es.addEventListener("verdict", (e) => onVerdict(JSON.parse(e.data)));
  es.addEventListener("alarm", (e) => onAlarm(JSON.parse(e.data)));
  es.addEventListener("advisory", (e) => onAdvisory(JSON.parse(e.data)));
  es.addEventListener("stats", (e) => onStats(JSON.parse(e.data)));
  es.onerror = () => {
    $("where").textContent = "Lost the engine. Reconnecting… (is tools/devserver.py or the QNX gateway running?)";
  };
}

const GATE_TEXT = { LEADOFF: "no shock: lead off", SATURATED: "no shock: saturated", LOCKOUT: "no shock: lockout" };

function onHello(h) {
  if (st.source) {                    // the engine restarted: start the strip over
    st.newest = -1; st.clock = null; st.marks = []; st.buf.fill(0);
  }
  st.source = h.source;
  const on = h.source === "qnx" ? "QNX 8.0" : "a development host, not QNX";
  const env = h.env && h.env !== on ? ` ${h.env}.` : "";
  $("where").textContent = `Record ${String(h.record).split("/").pop()}, running on ${on}.${env}`;
  $("vm-note").textContent = /\bVM\b|QEMU|WSL/i.test(h.env)
    ? "Measured inside a virtual machine. VM timing is not hardware timing."
    : "";
  const dev = h.source !== "qnx";
  document.querySelectorAll("button.ai").forEach((b) => { b.disabled = dev; });
  $("ai-note").hidden = !dev;
  $("pi-note").hidden = !dev;
  $("pi").disabled = dev;
  if (dev) $("health-table").tBodies[0].innerHTML =
    '<tr><td colspan="7" class="empty">One process on a development host. On QNX each part is its own process, listed here with its restarts.</td></tr>';
  setMode(h.mode || "sync", false);
}

function onEcg(d) {
  const v = d.v;
  for (let i = 0; i < v.length; i++) st.buf[(d.idx0 + i) & MASK] = v[i];
  const last = d.idx0 + v.length - 1;
  if (last <= st.newest) return;
  st.newest = last;
  const now = performance.now();
  if (!st.clock) { st.clock = { idx: last, t: now }; return; }
  const predicted = st.clock.idx + ((now - st.clock.t) * FS) / 1000;
  const err = last - predicted;
  if (Math.abs(err) > FS / 4) st.clock = { idx: last, t: now };   // stall or jump: re-anchor
  else st.clock.idx += err * 0.05;                                 // gentle drift correction
}

function mark(idx, kind, text) {
  st.marks.push({ idx, kind, text });
  if (st.marks.length > 600) st.marks.splice(0, st.marks.length - 600);
}

let lastHr = "--";
function showHr() {
  // never show a stale rate while the signal says there is no rhythm to count
  const hr = st.alarms.has("ASYSTOLE") || st.alarms.has("LEAD_OFF") ? "--" : lastHr;
  $("hr").textContent = hr;
  $("hr-w").textContent = hr;
}
function onBeat(d) {
  lastHr = d.hr_x10 > 0 ? Math.round(d.hr_x10 / 10) : "--";
  showHr();
}

function onVerdict(d) {
  if (d.verdict !== "ON_BEAT") mark(d.r_idx, "verdict", d.verdict.replace("_", " ").toLowerCase());
  if (d.verdict === "MISSED" || d.verdict === "SPURIOUS") return;
  const ms = d.delay_us / 1000;
  const i = Math.min(st.hist.length - 1, Math.max(0, Math.floor((ms - HIST_LO) / HIST_BIN)));
  st.hist[i]++;
  drawHist();
}

const ALARM_TEXT = {
  ASYSTOLE: "Asystole: no beat for 4 seconds",
  BRADY: "Bradycardia: under 40 bpm",
  TACHY: "Tachycardia: over 150 bpm",
  LEAD_OFF: "Lead off: check the electrode",
};

function onAlarm(d) {
  if (d.state === "raised") st.alarms.add(d.name); else st.alarms.delete(d.name);
  showHr();
  const banner = $("alarm");
  banner.hidden = st.alarms.size === 0;
  banner.textContent = [...st.alarms].map((n) => ALARM_TEXT[n] || n).join("  ·  ");
  $("alarms-now").textContent = st.alarms.size ? [...st.alarms].join(", ") : "None";
  const log = $("alarm-log");
  log.querySelector(".empty")?.remove();
  const li = document.createElement("li");
  li.className = d.state;
  const t = (d.idx / FS).toFixed(3);
  li.innerHTML = `<b></b> ${d.state} at sample ${d.idx} (${t} s)`;
  li.querySelector("b").textContent = d.name;
  log.prepend(li);
  mark(d.idx, "alarm", `${d.name} ${d.state}`);
}

function onAdvisory(d) {
  mark(d.idx, "ai", d.class);
  if (d.class in st.adv) st.adv[d.class]++;
  st.advTotal++;
  $("adv-count").textContent = st.advTotal.toLocaleString();
  const names = { N: "Normal", S: "Supraventricular ectopic", V: "Ventricular ectopic", F: "Fusion", Q: "Unknown" };
  $("adv-table").tBodies[0].innerHTML = Object.keys(st.adv)
    .map((k) => `<tr><td>${names[k]} (${k})</td><td>${st.adv[k]}</td></tr>`).join("");
}

const ms = (us) => (us / 1000).toFixed(1) + " ms";
function onStats(s) {
  $("shockable").textContent = s.beats ? s.shockable_pct.toFixed(2) + " %" : "--";
  $("beats").textContent = s.beats.toLocaleString();
  $("skips").textContent = s.skips.toLocaleString();
  $("escapes").textContent = s.escapes.toLocaleString();
  $("gated").textContent = s.gated != null ? s.gated.toLocaleString() + (s.leadoff ? " (lead off now)" : s.lockout ? " (lockout)" : "") : "--";
  $("t-shock").textContent = s.shock.p50_us ? ms(s.shock.p50_us) : "--";
  $("t-shock-max").textContent = s.shock.max_us ? ms(s.shock.max_us) : "--";
  if (s.mode && s.mode !== st.mode) setMode(s.mode, false);
  $("hog").setAttribute("aria-pressed", s.hog ? "true" : "false");
  const cpus = s.hog_threads ? `${s.hog_threads} CPU${s.hog_threads === 1 ? "" : "s"}` : "the CPUs";
  $("hog").textContent = s.hog ? "Stop the CPU load" : `Load ${cpus}`;
  if (s.therapy) onTherapy(s.therapy);
  $("hog").title = s.hog_threads ? "Busy threads at priority 40: above the AI, the dashboard and the network, below the safety path. One CPU is left free so this page keeps updating; the all-CPU case is in the measured runs below." : "";
}

/* ---------- commands ---------- */
async function send(path, done) {
  try {
    const r = await fetch(path, { method: "POST" });
    $("cmd-status").textContent = r.ok ? done : await r.text();
  } catch {
    $("cmd-status").textContent = "Command not sent: the engine is not reachable.";
  }
}
const DONE = {
  "/chaos/asystole": "Asystole simulated: the signal is flat. The alarm should fire 4.0 s after the last beat.",
  "/chaos/leadoff": "Lead-off simulated: the signal is saturated. No shock fires while the lead is off, nor for 4 beats after it returns.",
  "/chaos/normal": "Signal restored.",
  "/chaos/ai-crash": "AI crashed. Watch it restart in the health view.",
  "/chaos/ai-hang": "AI hung. The supervisor should kill and restart it.",
  "/chaos/ai-leak": "AI leaking memory. Its memory limit should stop it.",
};
document.querySelectorAll("button[data-cmd]").forEach((b) =>
  b.addEventListener("click", () => send(b.dataset.cmd, DONE[b.dataset.cmd])));
$("hog").addEventListener("click", () => {
  const on = $("hog").getAttribute("aria-pressed") !== "true";
  $("hog").setAttribute("aria-pressed", String(on));
  send(on ? "/chaos/hog-on" : "/chaos/hog-off", on ? "Every CPU is now loaded." : "CPU load stopped.");
});

/* ---------- therapyd: priority inheritance on/off, per-channel bars ---------- */
function onTherapy(t) {
  const pi = !!t.pi;
  $("pi").setAttribute("aria-pressed", String(pi));
  $("pi").textContent = "Priority inheritance: " + (pi ? "on" : "off");
  const rows = t.modes.filter((m) => m.requests || m.stale);
  if (!rows.length) return;
  const max = Math.max(...rows.map((m) => m.requests));
  const name = (m) => m.mode === "inheritance" ? "Inheritance on" : "Inheritance off (fixed priority)";
  $("th-bars").innerHTML = rows.map((m) => {
    const w = (n) => max ? (100 * n / max).toFixed(2) + "%" : "0";
    const pct = m.requests ? (100 * m.ok / m.requests).toFixed(1) + " % in time" : "";
    return `<div class="th-row"><div class="lbl"><b>${name(m)}</b><span>${m.ok} of ${m.requests} ${pct ? "(" + pct + ")" : ""}</span></div>
      <div class="th-bar" role="img" aria-label="${name(m)}: ${m.ok} in time, ${m.timeouts} no reply, ${m.stale} acted late">
      <span class="ok" style="width:${w(m.ok)}"></span><span class="to" style="width:${w(m.timeouts)}"></span><span class="late" style="width:${w(m.stale)}"></span></div>
      <div class="lbl"><span>no reply ${m.timeouts}, acted late ${m.stale}, stale and refused ${m.refused || 0}</span></div></div>`;
  }).join("") + (t.down ? `<p class="note">${t.down} request(s) found therapyd not running (restarting).</p>` : "");
  $("th-table").querySelector("tbody").innerHTML = t.modes.map((m) =>
    `<tr><th scope="row">${name(m)}</th><td>${m.requests}</td><td>${m.ok}</td><td>${m.timeouts}</td><td>${m.stale}</td><td>${m.refused || 0}</td></tr>`).join("");
}
$("pi").addEventListener("click", () => {
  const on = $("pi").getAttribute("aria-pressed") !== "true";
  send(on ? "/therapy/pi-on" : "/therapy/pi-off", on
    ? "Priority inheritance on: therapyd runs at syncd's priority while it fires."
    : "Priority inheritance off: therapyd stays at priority 10. Load the CPUs to see what that costs.");
});

/* measured therapyd runs on QNX (bench/make_dashboard_therapy.py): one row per channel */
function drawTherapyBench(runs) {
  if (!runs.length) return;
  const fmt = (x) => x == null ? "--" : x.toFixed(1) + " ms";
  const n = (x, bad) => `<td${x && bad ? ' class="bad"' : ""}>${x.toLocaleString()}</td>`;
  $("th-bench").querySelector("tbody").innerHTML = runs.map((r) =>
    `<tr><th scope="row">${r.label}</th>${n(r.on_beat)}${n(r.late, 1)}${n(r.vulnerable, 1)}${n(r.no_shock, 1).replace("</td>", r.acted_after_run ? ` (then ${r.acted_after_run} fired after the run)</td>` : "</td>")}` +
    `<td>${fmt(r.p50_ms)} / ${fmt(r.max_ms)}</td></tr>`).join("");
  $("th-bench-sub").textContent = `Out of ${runs[0].beats} beats per run. Time to shock: from the true R wave to our shock.`;
  $("th-bench-env").textContent = [...new Set(runs.map((r) => r.env))].join(" | ");
  $("th-bench-fig").hidden = false;
}

function setMode(m, post = true) {
  st.mode = m;
  $("mode-sync").setAttribute("aria-pressed", String(m === "sync"));
  $("mode-watch").setAttribute("aria-pressed", String(m === "watch"));
  document.querySelectorAll(".sync-only").forEach((e) => { e.hidden = m !== "sync"; });
  document.querySelectorAll(".watch-only").forEach((e) => { e.hidden = m !== "watch"; });
  if (post) send("/mode/" + m, m === "sync" ? "Sync mode." : "Watch mode.");
}
$("mode-sync").addEventListener("click", () => setMode("sync"));
$("mode-watch").addEventListener("click", () => setMode("watch"));

/* ---------- rhythm strip (25 mm/s, 10 mm/mV, like chart paper) ---------- */
const cv = $("strip");
const ctx = cv.getContext("2d");
const reduced = matchMedia("(prefers-reduced-motion: reduce)");
let lastStep = 0;

function frame(now) {
  requestAnimationFrame(frame);
  if (reduced.matches && now - lastStep < 250) return;   // step instead of glide
  lastStep = now;
  draw(now);
}

function draw(now) {
  const dpr = window.devicePixelRatio || 1;
  const W = cv.clientWidth, H = cv.clientHeight;
  if (cv.width !== Math.round(W * dpr) || cv.height !== Math.round(H * dpr)) {
    cv.width = Math.round(W * dpr); cv.height = Math.round(H * dpr);
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, W, H);

  const seconds = Math.max(3, Math.min(6, W / 130));
  const pxmm = W / (seconds * 25);
  const span = seconds * FS;
  const right = st.clock ? st.clock.idx + ((now - st.clock.t) * FS) / 1000 - LAG : 0;
  const left = right - span;
  const x = (idx) => ((idx - left) / span) * W;
  const sampPerMm = FS / 25;

  // grid moves with the paper
  const firstMm = Math.ceil(left / sampPerMm);
  for (let m = firstMm; m * sampPerMm <= right; m++) {
    const gx = Math.round(x(m * sampPerMm)) + 0.5;
    ctx.strokeStyle = m % 5 === 0 ? "#e3a495" : "#f0cfc6";
    ctx.lineWidth = m % 5 === 0 ? 1 : 0.6;
    ctx.beginPath(); ctx.moveTo(gx, 0); ctx.lineTo(gx, H); ctx.stroke();
  }
  const mid = H * 0.55;
  for (let k = -Math.ceil(mid / pxmm); k * pxmm + mid <= H; k++) {
    const gy = Math.round(mid + k * pxmm) + 0.5;
    ctx.strokeStyle = k % 5 === 0 ? "#e3a495" : "#f0cfc6";
    ctx.lineWidth = k % 5 === 0 ? 1 : 0.6;
    ctx.beginPath(); ctx.moveTo(0, gy); ctx.lineTo(W, gy); ctx.stroke();
  }

  if (!st.clock) {
    ctx.fillStyle = "#625a57";
    ctx.font = "16px Bahnschrift, 'Arial Narrow', sans-serif";
    ctx.fillText("Waiting for the ECG stream…", 16, mid);
    return;
  }

  // trace, centred on the visible mean so baseline offsets don't push it off the paper
  const a = Math.max(0, Math.ceil(left)), b = Math.min(st.newest, Math.floor(right));
  let sum = 0, n = 0;
  for (let i = a; i <= b; i++) { sum += st.buf[i & MASK]; n++; }
  const base = n ? sum / n : 0;
  const y = (v) => Math.max(2, Math.min(H - 2, mid - ((v - base) / ADU_PER_MV) * 10 * pxmm));
  ctx.strokeStyle = "#24262c";
  ctx.lineWidth = 1.6;
  ctx.lineJoin = "round";
  ctx.beginPath();
  for (let i = a; i <= b; i++) {
    const px = x(i), py = y(st.buf[i & MASK]);
    if (i === a) ctx.moveTo(px, py); else ctx.lineTo(px, py);
  }
  ctx.stroke();

  // marks
  ctx.font = "12px Bahnschrift, 'Arial Narrow', sans-serif";
  ctx.textAlign = "center";
  const top = 6, tri = 9;
  for (const mk of st.marks) {
    if (mk.idx < left - 40 || mk.idx > right) continue;
    const mx = x(mk.idx);
    switch (mk.kind) {
      case "shock":
        ctx.fillStyle = "#1f4fa8";
        ctx.beginPath(); ctx.moveTo(mx - tri / 2 - 1, top); ctx.lineTo(mx + tri / 2 + 1, top); ctx.lineTo(mx, top + tri); ctx.fill();
        break;
      case "skip":
        ctx.strokeStyle = "#1f4fa8"; ctx.lineWidth = 1.4;
        ctx.beginPath(); ctx.moveTo(mx - tri / 2 - 1, top); ctx.lineTo(mx + tri / 2 + 1, top); ctx.lineTo(mx, top + tri); ctx.closePath(); ctx.stroke();
        ctx.beginPath(); ctx.moveTo(mx - tri / 2, top + tri); ctx.lineTo(mx + tri / 2, top); ctx.stroke();
        ctx.fillStyle = "#1f4fa8"; ctx.fillText("skipped", mx, top + tri + 13);
        break;
      case "gate":
        ctx.strokeStyle = "#a8231b"; ctx.lineWidth = 1.4; ctx.setLineDash([3, 2]);
        ctx.beginPath(); ctx.moveTo(mx - tri / 2 - 1, top); ctx.lineTo(mx + tri / 2 + 1, top); ctx.lineTo(mx, top + tri); ctx.closePath(); ctx.stroke();
        ctx.setLineDash([]);
        ctx.fillStyle = "#a8231b"; ctx.fillText(mk.text, mx, top + tri + 13);
        break;
      case "verdict":
        ctx.fillStyle = "#a8231b"; ctx.fillText(mk.text, mx, top + tri + 27);
        break;
      case "truth":
        ctx.fillStyle = "#625a57"; ctx.fillText(mk.text, mx, H - 8);
        break;
      case "ai":
        if (st.mode === "watch") {
          ctx.fillStyle = mk.text === "N" ? "#24262c" : "#a8231b";
          ctx.font = "bold 13px Bahnschrift, 'Arial Narrow', sans-serif";
          ctx.fillText(mk.text, mx, H - 24);
          ctx.font = "12px Bahnschrift, 'Arial Narrow', sans-serif";
        }
        break;
      case "alarm":
        ctx.strokeStyle = "#a8231b"; ctx.lineWidth = 1.5; ctx.setLineDash([4, 3]);
        ctx.beginPath(); ctx.moveTo(mx, 0); ctx.lineTo(mx, H); ctx.stroke(); ctx.setLineDash([]);
        ctx.fillStyle = "#a8231b"; ctx.textAlign = "left"; ctx.fillText(mk.text, mx + 4, top + tri + 27); ctx.textAlign = "center";
        break;
    }
  }

  // row labels and scale, on a paper-coloured patch so marks scrolling underneath stay legible
  const label = (text, lx, ly, align) => {
    ctx.textAlign = align;
    const tw = ctx.measureText(text).width;
    ctx.fillStyle = "rgba(250,241,236,0.92)";
    ctx.fillRect(align === "left" ? lx - 3 : lx - tw - 3, ly - 11, tw + 6, 15);
    ctx.fillStyle = "#625a57";
    ctx.fillText(text, lx, ly);
  };
  label("annotated", 6, H - 8, "left");
  if (st.mode === "watch") label("AI", 6, H - 24, "left");
  label("25 mm/s, 10 mm/mV", W - 6, 18, "right");
}
requestAnimationFrame(frame);

/* ---------- shock-time histogram ---------- */
const svg = $("hist");
const tip = $("tip");
const NS = "http://www.w3.org/2000/svg";
function el(tag, attrs, text) {
  const e = document.createElementNS(NS, tag);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  if (text != null) e.textContent = text;
  return e;
}
function binLabel(i) {
  const lo = HIST_LO + i * HIST_BIN;
  if (i === 0) return `${lo + HIST_BIN} ms early or more`;
  if (i === st.hist.length - 1) return `${lo} ms or later`;
  return lo < 0 ? `${-lo - HIST_BIN} to ${-lo} ms early` : `${lo} to ${lo + HIST_BIN} ms`;
}
function drawHist() {
  const W = 640, H = 216, L = 34, R = 8, T = 22, B = 46;
  const pw = W - L - R, ph = H - T - B;
  const sx = (msv) => L + ((msv - HIST_LO) / (HIST_HI - HIST_LO)) * pw;
  const max = Math.max(1, ...st.hist);
  svg.replaceChildren();
  // context bands: the sync window, and where the vulnerable window can begin
  svg.append(el("rect", { x: sx(-40), y: T, width: sx(60) - sx(-40), height: ph, class: "band-ok" }));
  svg.append(el("text", { x: sx(-40) + 4, y: T - 6, class: "band-label" }, "On the beat: 40 ms before to 60 ms after R"));
  svg.append(el("rect", { x: sx(120), y: T, width: sx(HIST_HI) - sx(120), height: ph, class: "band-bad" }));
  svg.append(el("text", { x: sx(HIST_HI), y: T - 6, class: "band-label", "text-anchor": "end" }, "Vulnerable window can start"));
  // bars: 2 px gap, rounded data end
  const bw = (pw / st.hist.length);
  st.hist.forEach((c, i) => {
    const lo = HIST_LO + i * HIST_BIN;
    const h = (c / max) * ph;
    const bx = L + i * bw + 1, w = bw - 2;
    if (c > 0) {
      const r = Math.min(4, w / 2, h);
      const yTop = T + ph - h;
      const d = `M${bx},${T + ph}V${yTop + r}Q${bx},${yTop} ${bx + r},${yTop}H${bx + w - r}Q${bx + w},${yTop} ${bx + w},${yTop + r}V${T + ph}Z`;
      svg.append(el("path", { d, class: "bar" + (lo >= 60 || lo < -40 ? " out" : "") }));
    }
    const hit = el("rect", { x: L + i * bw, y: T, width: bw, height: ph, class: "hit" });
    hit.addEventListener("pointerenter", () => {
      tip.hidden = false;
      tip.textContent = `${binLabel(i)}: ${c} shock${c === 1 ? "" : "s"}`;
      const box = svg.getBoundingClientRect();
      tip.style.left = ((L + (i + 0.5) * bw) / W) * box.width + "px";
      tip.style.top = ((T + ph - h) / H) * box.height + svg.offsetTop + "px";
    });
    hit.addEventListener("pointerleave", () => { tip.hidden = true; });
    svg.append(hit);
  });
  svg.append(el("line", { x1: L, x2: W - R, y1: T + ph + 0.5, y2: T + ph + 0.5, class: "axis" }));
  for (let t = -40; t <= HIST_HI; t += 20) {
    svg.append(el("text", { x: sx(t), y: T + ph + 16, "text-anchor": "middle" }, t === 0 ? "R" : `${t > 0 ? "+" : ""}${t}`));
  }
  svg.append(el("text", { x: W - R, y: H - 4, "text-anchor": "end" }, "ms after the true R wave"));
  svg.append(el("text", { x: L - 6, y: T + 10, "text-anchor": "end" }, String(max)));
  svg.append(el("text", { x: L - 6, y: T + ph, "text-anchor": "end" }, "0"));
  $("hist-table").tBodies[0].innerHTML = st.hist
    .map((c, i) => (c ? `<tr><td>${binLabel(i)}</td><td>${c}</td></tr>` : "")).join("");
}
drawHist();

/* ---------- process health ---------- */
function onHealth(h) {
  const rows = (h.procs || []).map((p) => {
    const tr = document.createElement("tr");
    if (p.state !== "running") tr.className = "down";
    const cells = [p.name, p.state === "running" ? "Running" : "Restarting", p.pid || "--", p.restarts,
      p.hb_kills, p.last_exit || "--",
      p.restarts ? (("restart_ok" in p ? p.restart_ok : p.max_restart_ms < 100) ? "Yes" : "No") : "--"];
    cells.forEach((c, i) => {
      const td = document.createElement(i ? "td" : "th");
      if (!i) td.scope = "row";
      td.textContent = c;
      tr.append(td);
    });
    return tr;
  });
  const STATE = { running: "Running", restoring: "Restoring the network", failed: "Restore incomplete" };
  for (const v of h.services || []) {
    const tr = document.createElement("tr");
    tr.className = "service" + (v.state !== "running" ? " down" : "");
    const cells = [`${v.name} (network stack)`, STATE[v.state] || v.state, v.pid || "--", v.restarts, "--",
      v.restarts ? "killed" : "--", v.restarts ? "restored" : "--", "--"];
    cells.forEach((c, i) => {
      const td = document.createElement(i ? "td" : "th");
      if (!i) td.scope = "row";
      td.textContent = c;
      tr.append(td);
    });
    rows.push(tr);
    $("health-note").textContent = v.restarts
      ? `${v.name} is started by the image's launcher (SLM), not by us; the supervisor watches for its death and restores it. ` +
        `Restored ${v.restarts} time${v.restarts === 1 ? "" : "s"}: new stack, address, ssh and this page. ` +
        `During the last outage the shock timer saw ${v.during.beats} beats: ${v.during.on_beat} shocked on the beat, ${v.during.late} late, ${v.during.skipped} skipped. ` +
        "It never uses the network."
      : `${v.name} (the network stack) is started by the image's launcher, not by us; the supervisor restores it if it dies. ` +
        "Recovery for our processes: from the supervisor noticing a death to the new process running (the AI: to its first heartbeat).";
  }
  if (rows.length) $("health-table").tBodies[0].replaceChildren(...rows);
}

/* ---------- measured therapyd runs on QNX (bench.json, from bench/make_dashboard_therapy.py) ---------- */
async function loadBench() {
  try {
    const r = await fetch("bench.json", { cache: "no-store" });
    if (!r.ok) throw new Error(r.status);
    drawTherapyBench((await r.json()).therapy || []);
  } catch {
    /* no measured runs on this machine: the panel stays hidden */
  }
}

loadBench();
connect();
