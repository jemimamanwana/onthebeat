/* Replay mode for the On the Beat dashboard.
 *
 * Loaded before app.js (an unchanged copy of dashboard/app.js). It replaces three things the
 * dashboard takes from the browser, so the dashboard code runs exactly as it does live:
 *   - EventSource: a player that feeds session.jsonl (the recorded SSE stream) at real speed
 *   - performance.now / requestAnimationFrame timestamps: a virtual clock that stops on pause,
 *     so the rhythm strip freezes instead of scrolling past the data
 *   - fetch POST: commands need the live system, so they are refused
 * Seeking resets the dashboard's state and re-feeds every event up to the new time (silently:
 * see feedUntil).
 */
"use strict";
(function () {
  const realNow = performance.now.bind(performance);
  const realRaf = window.requestAnimationFrame.bind(window);
  const BASE = 100000;                      // keep the virtual clock positive and well away from 0
  let vt = 0;                               // media time, ms
  let playing = false, lastReal = realNow();
  function tick() {
    const r = realNow();
    if (playing) vt += r - lastReal;
    lastReal = r;
    return vt;
  }
  performance.now = () => BASE + tick();
  window.requestAnimationFrame = (cb) => realRaf(() => cb(BASE + tick()));

  /* ---------- the stand-in EventSource ---------- */
  let source = null;
  class ReplayEventSource {
    constructor() { this.listeners = {}; this.onerror = null; source = this; }
    addEventListener(type, fn) { (this.listeners[type] = this.listeners[type] || []).push(fn); }
    emit(type, data) {
      if (type === "gap") { if (this.onerror) this.onerror(); return; }
      const fns = this.listeners[type];
      if (!fns) return;
      const ev = { type, data: JSON.stringify(data) };
      for (const fn of fns) fn(ev);
    }
    close() {}
  }
  window.EventSource = ReplayEventSource;

  /* ---------- commands are refused ---------- */
  const realFetch = window.fetch.bind(window);
  window.fetch = (url, opt) => {
    if (opt && opt.method && opt.method.toUpperCase() !== "GET")
      return Promise.resolve(new Response("This is a recording: commands need the live system.", { status: 409 }));
    return realFetch(url, opt);
  };

  /* ---------- player ---------- */
  const $ = (id) => document.getElementById(id);
  let events = [], scenes = [], next = 0, duration = 1;
  const LOCK_TIP = "Needs the live system. This page replays a recording.";

  function lockControls() {
    document.querySelectorAll(".controls button, #pi, #mode-sync, #mode-watch").forEach((b) => {
      b.disabled = false;                   // app.js may toggle this; we use aria-disabled instead
      b.setAttribute("aria-disabled", "true");
      b.classList.add("replay-off");
      b.title = LOCK_TIP;
    });
  }
  // stop clicks on locked buttons before app.js's own handlers see them (tooltips still work)
  window.addEventListener("click", (e) => {
    const b = e.target.closest && e.target.closest("button.replay-off");
    if (b) { e.stopImmediatePropagation(); e.preventDefault(); }
  }, true);

  const fmt = (ms) => { const s = Math.max(0, Math.round(ms / 1000)); return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, "0")}`; };

  // Sound (sound.js) plays only events at the current playback time: everything fed by a
  // seek, or more than 300 ms behind the clock (catching up after the tab was in the
  // background), is fed with OTBSound.quiet set, so it updates state but makes no sound.
  function feedUntil(t, seeking) {
    const snd = window.OTBSound;
    while (next < events.length && events[next].t * 1000 <= t) {
      const e = events[next++];
      if (e.type === "scene") continue;
      if (snd) snd.quiet = !!seeking || e.t * 1000 < t - 300;
      if (source) source.emit(e.type, e.data);
    }
    if (snd) snd.quiet = false;
  }

  let sceneNow = null;
  function paintBar() {
    $("rp-pos").value = String(Math.round(vt));
    $("rp-time").textContent = `${fmt(vt)} / ${fmt(duration)}`;
    let cur = null;
    for (const s of scenes) if (s.t * 1000 <= vt + 1) cur = s;
    if (cur !== sceneNow) {
      sceneNow = cur;
      $("rp-scene").textContent = cur ? `Scene ${cur.data.n}: ${cur.data.title}` : "";
      document.querySelectorAll(".rp-mark").forEach((m) => m.classList.toggle("now", cur && m.dataset.n === String(cur.data.n)));
    }
    $("rp-play").textContent = playing ? "Pause" : (vt >= duration ? "Play again" : "Play");
    $("rp-play").setAttribute("aria-label", playing ? "Pause the replay" : "Play the replay");
  }

  function resetDashboard() {
    /* eslint-disable no-undef -- app.js's top-level bindings are shared by classic scripts */
    st.newest = -1; st.clock = null; st.marks = []; st.buf.fill(0); st.hist.fill(0);
    for (const k in st.adv) st.adv[k] = 0;
    st.advTotal = 0; st.alarms.clear(); st.source = null;
    lastHr = "--"; lastStep = 0;
    $("alarm").hidden = true;
    $("alarm-log").innerHTML = INITIAL.alarmLog;
    $("th-bars").innerHTML = INITIAL.thBars;
    $("health-table").tBodies[0].innerHTML = INITIAL.health;
    $("adv-count").textContent = "--";
    $("adv-table").tBodies[0].innerHTML = "";
    ["shockable", "beats", "skips", "escapes", "gated", "t-shock", "t-shock-max", "hr", "hr-w"]
      .forEach((id) => { $(id).textContent = "--"; });
    drawHist();
    /* eslint-enable no-undef */
  }

  function seek(ms) {
    ms = Math.max(0, Math.min(duration, ms));
    resetDashboard();
    next = 0;
    vt = ms; lastReal = realNow();
    feedUntil(ms, true);
    lockControls();
    paintBar();
  }

  function play() {
    if (vt >= duration) seek(0);
    playing = true; lastReal = realNow(); paintBar();
  }
  function pause() { tick(); playing = false; paintBar(); }

  setInterval(() => {
    if (!playing) return;
    const t = tick();
    feedUntil(t);
    if (t >= duration) { vt = duration; playing = false; }
    lockControls();
    paintBar();
  }, 40);

  let INITIAL = null;
  async function load() {
    INITIAL = {
      alarmLog: $("alarm-log").innerHTML,
      thBars: $("th-bars").innerHTML,
      health: $("health-table").tBodies[0].innerHTML,
    };
    lockControls();
    let text;
    try {
      const r = await realFetch("session.jsonl");
      if (!r.ok) throw new Error(r.status);
      text = await r.text();
    } catch (e) {
      $("rp-scene").textContent = "Could not load the recording (session.jsonl). Open this page through a web server, e.g. GitHub Pages.";
      return;
    }
    const lines = text.split("\n").filter(Boolean).map((l) => JSON.parse(l));
    const meta = lines[0].type === "meta" ? lines.shift().data : {};
    events = lines;
    scenes = events.filter((e) => e.type === "scene");
    duration = Math.ceil((events.length ? events[events.length - 1].t : 0) * 1000);
    if (meta.recorded) $("rp-date").textContent = new Date(meta.recorded + "T12:00:00Z")
      .toLocaleDateString("en-GB", { day: "numeric", month: "short", year: "numeric" });
    const pos = $("rp-pos");
    pos.max = String(duration);
    pos.disabled = false;
    $("rp-play").disabled = false;
    const marks = $("rp-marks");
    for (const s of scenes) {
      const b = document.createElement("button");
      b.type = "button";
      b.className = "rp-mark";
      b.dataset.n = String(s.data.n);
      b.style.left = (100 * s.t * 1000 / duration).toFixed(3) + "%";
      b.textContent = String(s.data.n);
      b.title = `Scene ${s.data.n}: ${s.data.title} (${fmt(s.t * 1000)})`;
      b.setAttribute("aria-label", `Jump to scene ${s.data.n}: ${s.data.title}`);
      b.addEventListener("click", () => { seek(s.t * 1000); });
      marks.append(b);
    }
    const list = $("rp-scenes");
    list.innerHTML = scenes.map((s) => `<li><button type="button" data-t="${s.t}">${fmt(s.t * 1000)}</button> ${s.data.n}. ${s.data.title.replace(/[<&]/g, (c) => c === "<" ? "&lt;" : "&amp;")}</li>`).join("");
    list.querySelectorAll("button").forEach((b) => b.addEventListener("click", () => seek(Number(b.dataset.t) * 1000)));
    pos.addEventListener("input", () => { const was = playing; playing = false; seek(Number(pos.value)); playing = was; lastReal = realNow(); });
    $("rp-play").addEventListener("click", () => (playing ? pause() : play()));
    document.addEventListener("keydown", (e) => {
      if (e.code === "Space" && !/INPUT|BUTTON|SUMMARY|TEXTAREA/.test(document.activeElement.tagName)) {
        e.preventDefault(); playing ? pause() : play();
      }
    });
    seek(0);
    const start = new URLSearchParams(location.search).get("t");
    if (start) seek(Number(start) * 1000);
    if (!matchMedia("(prefers-reduced-motion: reduce)").matches) play();
  }
  window.addEventListener("DOMContentLoaded", () => {
    // app.js has run by now (it is a classic script after this one): start the player
    load();
  });
})();
