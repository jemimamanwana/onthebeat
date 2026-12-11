/* "Hear the heartbeat": optional sound for the dashboard and the replay.
 *
 * Loaded before app.js (and, in the replay, after replay.js). It wraps window.EventSource so
 * every stream app.js opens also feeds this file; app.js itself is unchanged.
 *
 *   heartbeat  a soft, low thump for every R wave that passes in the signal (`truth` events:
 *              the record's beat annotations, sent by the gateway straight from the sample
 *              ring). Not syncd's `beat` events: those stop while syncd is stuck waiting on
 *              therapyd, which would silence the heart along with the shocks.
 *   shock      a short click for every delivered shock (`shock` events). A skipped beat plays
 *              nothing, so a missing click is audible.
 *
 * Only events at the current time make a sound: an event whose R wave is more than 0.5 s
 * behind the newest ECG sample is silent (a late flush after a stall), and the replay sets
 * OTBSound.quiet while it seeks or catches up. Tones are made with the Web Audio API; there
 * are no audio files. Sound is off until the user turns it on; the choice is remembered.
 */
"use strict";
(function () {
  const FS = 360;
  const FRESH = 0.5 * FS;              // samples: older than this is not "now"
  const KEY = "otb.sound";
  const STOP_AFTER = 3;                // heartbeats in a row with no shock = "shocks stopped"
  const $ = (id) => document.getElementById(id);

  /* ---------- preferences ---------- */
  const clamp01 = (x) => (Number.isFinite(x) ? Math.min(1, Math.max(0, x)) : 0.6);
  let prefs = { on: false, vol: 0.6 };
  try {
    const s = JSON.parse(localStorage.getItem(KEY) || "null");
    if (s && typeof s === "object") prefs = { on: !!s.on, vol: clamp01(Number(s.vol)) };
  } catch { /* storage blocked or corrupt: keep the defaults */ }
  function save() {
    try { localStorage.setItem(KEY, JSON.stringify(prefs)); } catch { /* not persisted */ }
  }

  /* ---------- audio ---------- */
  let ac = null, master = null, noise = null;
  function audio() {
    if (!ac) {
      const AC = window.AudioContext || window.webkitAudioContext;
      if (!AC) return null;
      ac = new AC();
      master = ac.createGain();
      master.gain.value = prefs.vol;
      master.connect(ac.destination);
      noise = ac.createBuffer(1, Math.round(ac.sampleRate * 0.03), ac.sampleRate);
      const d = noise.getChannelData(0);
      for (let i = 0; i < d.length; i++) d[i] = Math.random() * 2 - 1;
    }
    if (ac.state === "suspended") ac.resume().catch(() => {});
    return ac;
  }

  function thump() {                   // heartbeat: low sine falling in pitch, soft envelope
    const t = ac.currentTime + 0.005;
    const o = ac.createOscillator(), g = ac.createGain(), lp = ac.createBiquadFilter();
    o.type = "sine";
    o.frequency.setValueAtTime(72, t);
    o.frequency.exponentialRampToValueAtTime(44, t + 0.14);
    lp.type = "lowpass"; lp.frequency.value = 260;
    g.gain.setValueAtTime(0.0001, t);
    g.gain.exponentialRampToValueAtTime(0.9, t + 0.012);
    g.gain.exponentialRampToValueAtTime(0.0001, t + 0.26);
    o.connect(lp).connect(g).connect(master);
    o.start(t); o.stop(t + 0.3);
  }

  function click() {                   // shock: bright, very short noise tick plus a blip
    const t = ac.currentTime + 0.005;
    const n = ac.createBufferSource(), bp = ac.createBiquadFilter(), g = ac.createGain();
    n.buffer = noise;
    bp.type = "bandpass"; bp.frequency.value = 2600; bp.Q.value = 1.2;
    g.gain.setValueAtTime(0.55, t);
    g.gain.exponentialRampToValueAtTime(0.0001, t + 0.025);
    n.connect(bp).connect(g).connect(master);
    n.start(t); n.stop(t + 0.03);
    const o = ac.createOscillator(), og = ac.createGain();
    o.type = "triangle"; o.frequency.value = 1800;
    og.gain.setValueAtTime(0.25, t);
    og.gain.exponentialRampToValueAtTime(0.0001, t + 0.02);
    o.connect(og).connect(master);
    o.start(t); o.stop(t + 0.03);
  }

  /* ---------- visual cue (works with sound off) ---------- */
  function cue(cls, ms) {
    const c = $("snd-cue");
    if (!c) return;
    c.classList.remove(cls);
    void c.offsetWidth;                // restart the transition if it is still showing
    c.classList.add(cls);
    clearTimeout(c["t_" + cls]);
    c["t_" + cls] = setTimeout(() => c.classList.remove(cls), ms);
  }

  /* ---------- what the stream says ---------- */
  const s = { newest: -1, mode: "sync", pi: null, sinceShock: 0, seenShock: false, stopped: false,
    lastBeat: -1e9, lastClick: -1e9 };
  const api = { quiet: false };        // the replay sets this while it seeks or catches up
  window.OTBSound = api;

  function announce(text) {
    if (api.quiet) return;
    const l = $("snd-live");
    if (l) l.textContent = text;
  }
  const fresh = (idx) => s.newest < 0 || s.newest - idx <= FRESH;
  const audible = () => prefs.on && !api.quiet && !document.hidden && ac && ac.state === "running";

  function onHello() {
    s.newest = -1; s.sinceShock = 0; s.seenShock = false; s.stopped = false; s.pi = null;
  }
  function onEcg(d) {
    const last = d.idx0 + d.v.length - 1;
    if (last > s.newest) s.newest = last;
  }
  function onTruth(d) {
    if (s.mode === "sync" && s.seenShock && ++s.sinceShock >= STOP_AFTER && !s.stopped) {
      s.stopped = true;
      announce(s.pi === false ? "Shocks stopped: inheritance off. The heartbeat continues." : "Shocks stopped. The heartbeat continues.");
    }
    if (api.quiet || !fresh(d.idx)) return;
    const now = performance.now();
    if (now - s.lastBeat < 180) return;   // never a burst
    s.lastBeat = now;
    cue("beat", 160);
    if (audible()) thump();
  }
  function onShock(d) {
    s.sinceShock = 0;
    s.seenShock = true;
    if (s.stopped) { s.stopped = false; announce("Shocks resumed."); }
    if (api.quiet || !fresh(d.r_est_idx)) return;
    const now = performance.now();
    if (now - s.lastClick < 120) return;
    s.lastClick = now;
    cue("shock", 140);
    if (audible()) click();
  }
  function onStats(d) {
    if (d.mode) s.mode = d.mode;
    if (d.therapy && typeof d.therapy.pi !== "undefined") {
      const pi = !!d.therapy.pi;
      if (s.pi !== null && pi !== s.pi) announce(pi ? "Priority inheritance on." : "Priority inheritance off.");
      s.pi = pi;
    }
  }

  function tap(es) {
    const on = (type, fn) => es.addEventListener(type, (e) => {
      try { fn(JSON.parse(e.data)); } catch { /* a bad event never breaks the page */ }
    });
    on("hello", onHello);
    on("ecg", onEcg);
    on("truth", onTruth);
    on("shock", onShock);
    on("stats", onStats);
    return es;
  }
  const Base = window.EventSource;
  if (Base) {
    const Wrapped = function (url, opts) { return tap(new Base(url, opts)); };
    Wrapped.prototype = Base.prototype;
    window.EventSource = Wrapped;
  }

  /* ---------- controls ---------- */
  function paint() {
    const b = $("snd-toggle");
    if (!b) return;
    b.setAttribute("aria-pressed", String(prefs.on));
    b.textContent = prefs.on ? "Sound: on" : "Sound: off";
    b.title = prefs.on && (!ac || ac.state !== "running") ? "Click anywhere on the page to start the sound" : "";
  }
  window.addEventListener("DOMContentLoaded", () => {
    const b = $("snd-toggle"), v = $("snd-vol");
    if (!b) return;
    if (v) {
      v.value = String(Math.round(prefs.vol * 100));
      v.addEventListener("input", () => {
        prefs.vol = clamp01(Number(v.value) / 100);
        if (master) master.gain.value = prefs.vol;
        save();
      });
    }
    b.addEventListener("click", () => {
      prefs.on = !prefs.on;
      if (prefs.on) audio();
      save();
      paint();
      announce(prefs.on ? "Sound on: a low beat for each heartbeat, a click for each shock." : "Sound off.");
    });
    // a remembered "on" still needs one user gesture before the browser lets audio start
    const wake = () => { if (prefs.on) { audio(); paint(); } };
    window.addEventListener("pointerdown", wake, { capture: true });
    window.addEventListener("keydown", wake, { capture: true });
    paint();
  });
})();
