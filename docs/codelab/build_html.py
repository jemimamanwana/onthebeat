#!/usr/bin/env python3
"""Build docs/codelab/index.html from docs/codelab/README.md.

One self-contained page (no external fonts, scripts or styles): a step sidebar, a progress
tracker, copy buttons on commands, collapsible output and troubleshooting blocks, light and
dark mode. The README is the source of truth; run this after every edit so they never drift.

    python3 docs/codelab/build_html.py           # write index.html
    python3 docs/codelab/build_html.py --check   # exit 1 if index.html is out of date (CI)

Handles exactly the Markdown the README uses: headings, paragraphs, lists, tables, fenced
code, GitHub alerts (> [!NOTE] ...), <details>/<summary>, and inline code, bold, italics and
links. Standard library only.
"""
import html
import posixpath
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
SRC = HERE / "README.md"
OUT = HERE / "index.html"
REPO_BLOB = "https://github.com/jemimamanwana/onthebeat/blob/main/"
SELF_DIR = "docs/codelab/"
PAGES_URL = "https://jemimamanwana.github.io/onthebeat/docs/codelab/"

ALERTS = {
    "NOTE": ("note", "Note"),
    "IMPORTANT": ("check", "Checkpoint"),
    "TIP": ("try", "Try it"),
    "WARNING": ("trap", "Trap"),
    "CAUTION": ("trap", "Trap"),
}


# ---------------------------------------------------------------- inline

def link_target(url: str) -> str:
    """Relative links point at files in the repo: send them to GitHub, which renders them."""
    if re.match(r"^[a-z]+:", url) or url.startswith("#"):
        return url
    if url == "index.html":
        return "#top"
    path, _, frag = url.partition("#")
    full = posixpath.normpath(SELF_DIR + path)
    return REPO_BLOB + full + ("#" + frag if frag else "")


def inline(text: str) -> str:
    codes = []

    def keep_code(m):
        codes.append("<code>" + html.escape(m.group(1), quote=False) + "</code>")
        return f"\x00{len(codes) - 1}\x00"

    text = re.sub(r"`([^`]+)`", keep_code, text)
    text = html.escape(text, quote=False)

    def mk_link(m):
        label, url = m.group(1), m.group(2)
        if url == PAGES_URL:                       # the page linking to itself
            return f'<a href="{REPO_BLOB}{SELF_DIR}README.md">README on GitHub</a>'
        href = html.escape(link_target(url))
        ext = ' target="_blank" rel="noopener"' if href.startswith("http") else ""
        return f'<a href="{href}"{ext}>{label}</a>'

    text = re.sub(r"\[([^\]]+)\]\(([^)\s]+)\)", mk_link, text)
    text = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", text)
    text = re.sub(r"(?<![\w*])\*(?!\s)(.+?)(?<!\s)\*(?![\w*])", r"<em>\1</em>", text)
    text = text.replace(" · ", ' <span class="dot">·</span> ')
    return re.sub(r"\x00(\d+)\x00", lambda m: codes[int(m.group(1))], text)


def slug(text: str) -> str:
    m = re.match(r"Step (\d+)", text)
    if m:
        return "step-" + m.group(1)
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


# ---------------------------------------------------------------- blocks

def code_block(lang: str, body: str) -> str:
    esc = html.escape(body, quote=False)
    kind = {"sh": "cmd", "c": "src"}.get(lang, "out")
    label = {"sh": "shell", "c": "C"}.get(lang, "")
    head = ""
    if kind in ("cmd", "src"):
        head = (f'<div class="code-head"><span>{label}</span>'
                f'<button class="copy" type="button" aria-label="Copy {label} code">Copy</button></div>')
    return f'<div class="code {kind}">{head}<pre><code>{esc}</code></pre></div>'


def table(rows: list) -> str:
    def cells(line):
        return [c.strip() for c in line.strip().strip("|").split("|")]
    head, aligns, body = cells(rows[0]), cells(rows[1]), [cells(r) for r in rows[2:]]
    al = ["right" if a.endswith(":") and not a.startswith(":") else "left" for a in aligns]
    out = ['<div class="table-wrap"><table><thead><tr>']
    out += [f'<th style="text-align:{a}">{inline(h)}</th>' for h, a in zip(head, al)]
    out.append("</tr></thead><tbody>")
    for r in body:
        out.append("<tr>" + "".join(f'<td style="text-align:{a}">{inline(c)}</td>' for c, a in zip(r, al)) + "</tr>")
    out.append("</tbody></table></div>")
    return "".join(out)


def blocks(lines: list) -> str:
    out = []
    i = 0
    while i < len(lines):
        line = lines[i]
        s = line.strip()
        if not s:
            i += 1
            continue
        m = re.match(r"^```(\w*)\s*$", s)
        if m:
            j = i + 1
            while j < len(lines) and lines[j].strip() != "```":
                j += 1
            out.append(code_block(m.group(1), "\n".join(lines[i + 1:j])))
            i = j + 1
            continue
        if s.startswith("<details>"):
            out.append("<details>")
            i += 1
            continue
        if s.startswith("</details>"):
            out.append("</details>")
            i += 1
            continue
        m = re.match(r"^<summary>(.*)</summary>$", s)
        if m:
            text = m.group(1)
            kind = "out" if "output" in text.lower() else "fix" if "something else" in text.lower() else "ans"
            out[-1] = f'<details class="{kind}">' if out and out[-1] == "<details>" else out[-1]
            out.append(f"<summary>{inline(text)}</summary>")
            i += 1
            continue
        m = re.match(r"^(#{1,4}) (.*)$", s)
        if m:
            level, text = len(m.group(1)), m.group(2)
            t = re.match(r"^(.*?) \((\d+ min)\)$", text)
            title, mins = (t.group(1), t.group(2)) if t else (text, None)
            badge = f' <span class="mins">{mins}</span>' if mins else ""
            out.append(f'<h{level} id="{slug(title)}">{inline(title)}{badge}</h{level}>')
            i += 1
            continue
        if s.startswith("|") and i + 1 < len(lines) and re.match(r"^\|[\s:|-]+\|$", lines[i + 1].strip()):
            j = i
            while j < len(lines) and lines[j].strip().startswith("|"):
                j += 1
            out.append(table(lines[i:j]))
            i = j
            continue
        if s.startswith(">"):
            j = i
            inner = []
            while j < len(lines) and lines[j].strip().startswith(">"):
                inner.append(re.sub(r"^\s*> ?", "", lines[j]))
                j += 1
            m = re.match(r"^\[!(\w+)\]\s*$", inner[0].strip())
            if m and m.group(1) in ALERTS:
                cls, label = ALERTS[m.group(1)]
                body = blocks(inner[1:])
                out.append(f'<aside class="alert {cls}"><div class="alert-label">{label}</div>{body}</aside>')
            else:
                out.append(f"<blockquote>{blocks(inner)}</blockquote>")
            i = j
            continue
        if re.match(r"^(- |\d+\. )", s):
            ordered = bool(re.match(r"^\d+\. ", s))
            items = []
            j = i
            while j < len(lines) and lines[j].strip():
                t = lines[j]
                if re.match(r"^(- |\d+\. )", t.strip()) and not t.startswith("  "):
                    items.append(re.sub(r"^(- |\d+\. )", "", t.strip()))
                else:
                    items[-1] += " " + t.strip()
                j += 1
            tag = "ol" if ordered else "ul"
            out.append(f"<{tag}>" + "".join(f"<li>{inline(x)}</li>" for x in items) + f"</{tag}>")
            i = j
            continue
        j = i
        para = []
        while j < len(lines) and lines[j].strip() and not re.match(r"^(```|#|>|\||<details|</details|<summary|- |\d+\. )", lines[j].strip()):
            para.append(lines[j].strip())
            j += 1
        if not para:                                   # unknown construct: emit it as text
            para, j = [s], i + 1
        out.append(f"<p>{inline(' '.join(para))}</p>")
        i = j
    return "\n".join(out)


# ---------------------------------------------------------------- page

def build() -> str:
    lines = SRC.read_text(encoding="utf-8").split("\n")
    title = re.sub(r"^# ", "", lines[0]).strip()
    # split into sections at "## " headings; everything before the first is the intro
    sections, cur = [], {"h": None, "lines": []}
    for line in lines[1:]:
        if line.startswith("## "):
            sections.append(cur)
            cur = {"h": line[3:].strip(), "lines": [line]}
        else:
            cur["lines"].append(line)
    sections.append(cur)

    nav, body, steps = [], [], []
    for sec in sections:
        content = blocks(sec["lines"])
        if sec["h"] is None:
            body.append(f'<header class="intro">{content}</header>')
            continue
        t = re.match(r"^(.*?) \((\d+ min)\)$", sec["h"])
        name, mins = (t.group(1), t.group(2)) if t else (sec["h"], "")
        sid = slug(name)
        is_step = sid.startswith("step-")
        done = ""
        if is_step:
            steps.append(sid)
            done = (f'<label class="done"><input type="checkbox" data-step="{sid}"> '
                    f'I finished this step</label>')
        short = re.sub(r"^Step (\d+) · ", r"\1 · ", name)
        nav.append(f'<li><a href="#{sid}" data-sec="{sid}"{" class=step" if is_step else ""}>'
                   f'<span class="nav-check" aria-hidden="true"></span><span class="nav-name">{html.escape(short)}</span>'
                   f'{f"<span class=nav-min>{mins}</span>" if mins else ""}</a></li>')
        body.append(f'<section id="sec-{sid}" data-sec="{sid}">{content}{done}</section>')

    return TEMPLATE.format(
        title=html.escape(title),
        h1=inline(title),
        nav="\n".join(nav),
        body="\n".join(body),
        nsteps=len(steps),
        css=CSS,
        js=JS,
    )


CSS = r"""
:root{--bg:#fbfaf7;--fg:#1f2326;--muted:#5d666d;--line:#e3e0d8;--card:#ffffff;--code:#f2f0ea;
--accent:#c8243b;--accent-soft:#fbe9ec;--ok:#1d7a4f;--ok-soft:#e5f4ec;--note:#2f5f8a;--note-soft:#e8f0f7;
--try:#7a4fb0;--try-soft:#f1eafa;--trap:#a64b00;--trap-soft:#fdf0e3;--outbg:#16191c;--outfg:#d9e2e8;
--sans:system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue",Arial,sans-serif;
--mono:ui-monospace,SFMono-Regular,"Cascadia Code",Menlo,Consolas,"Liberation Mono",monospace}
@media (prefers-color-scheme:dark){:root:not([data-theme=light]){--bg:#121416;--fg:#e4e7ea;--muted:#9aa4ac;
--line:#2a2f34;--card:#181b1e;--code:#1e2226;--accent:#ff5a70;--accent-soft:#3a1c22;--ok:#5cd19a;--ok-soft:#173326;
--note:#8bbcec;--note-soft:#17293a;--try:#c3a1f0;--try-soft:#2a2038;--trap:#f0a35e;--trap-soft:#3a2614;--outbg:#0b0d0f}}
:root[data-theme=dark]{--bg:#121416;--fg:#e4e7ea;--muted:#9aa4ac;--line:#2a2f34;--card:#181b1e;--code:#1e2226;
--accent:#ff5a70;--accent-soft:#3a1c22;--ok:#5cd19a;--ok-soft:#173326;--note:#8bbcec;--note-soft:#17293a;
--try:#c3a1f0;--try-soft:#2a2038;--trap:#f0a35e;--trap-soft:#3a2614;--outbg:#0b0d0f}
*{box-sizing:border-box}
html{scroll-behavior:smooth;scroll-padding-top:4.5rem}
@media (prefers-reduced-motion:reduce){html{scroll-behavior:auto}}
body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.65 var(--sans);-webkit-text-size-adjust:100%}
a{color:var(--accent);text-underline-offset:2px}
code{font:0.88em var(--mono);background:var(--code);padding:.1em .35em;border-radius:4px;overflow-wrap:anywhere}
.topbar{position:sticky;top:0;z-index:20;display:flex;align-items:center;gap:.75rem;padding:.6rem 1rem;
background:color-mix(in srgb,var(--bg) 92%,transparent);backdrop-filter:blur(6px);border-bottom:1px solid var(--line)}
.brand{font-weight:700;letter-spacing:-.01em;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;flex:1;min-width:0}
.brand svg{vertical-align:-3px;margin-right:.4rem}
.progress{display:flex;align-items:center;gap:.5rem;font-size:.85rem;color:var(--muted);white-space:nowrap}
.bar{width:110px;height:6px;background:var(--line);border-radius:3px;overflow:hidden}
.bar span{display:block;height:100%;width:0;background:var(--ok);transition:width .3s}
.iconbtn{border:1px solid var(--line);background:var(--card);color:var(--fg);border-radius:8px;padding:.3rem .55rem;
font:inherit;font-size:.85rem;cursor:pointer}
.iconbtn:focus-visible,.copy:focus-visible,summary:focus-visible,a:focus-visible{outline:2px solid var(--accent);outline-offset:2px}
#navtoggle{display:none}
.layout{display:grid;grid-template-columns:270px minmax(0,1fr);max-width:1180px;margin:0 auto}
nav.side{position:sticky;top:3.3rem;align-self:start;height:calc(100vh - 3.3rem);overflow:auto;padding:1.25rem 1rem 2rem;
border-right:1px solid var(--line)}
nav.side ol{list-style:none;margin:0;padding:0}
nav.side a{display:flex;align-items:center;gap:.55rem;padding:.4rem .55rem;border-radius:7px;color:var(--fg);
text-decoration:none;font-size:.92rem;line-height:1.3}
nav.side a:hover{background:var(--code)}
nav.side a.active{background:var(--accent-soft);color:var(--accent);font-weight:600}
.nav-check{flex:none;width:14px;height:14px;border-radius:50%;border:1.5px solid var(--line)}
nav.side a:not(.step) .nav-check{visibility:hidden}
nav.side a.step.is-done .nav-check{background:var(--ok);border-color:var(--ok);
box-shadow:inset 0 0 0 2px var(--bg)}
.nav-name{flex:1}
.nav-min{font-size:.75rem;color:var(--muted)}
main{padding:1.5rem 2.5rem 5rem;min-width:0}
main>header h1,h1{font-size:2rem;line-height:1.2;letter-spacing:-.02em;margin:.5rem 0 .75rem}
h2{font-size:1.45rem;line-height:1.3;margin:0 0 .75rem;letter-spacing:-.01em}
section{padding:2.25rem 0 1rem;border-top:1px solid var(--line)}
.intro{padding-bottom:1rem}
.intro>p:first-of-type{font-size:1.1rem}
.mins{font-size:.8rem;font-weight:500;color:var(--muted);border:1px solid var(--line);border-radius:999px;
padding:.05rem .5rem;vertical-align:middle;margin-left:.35rem}
.dot{color:var(--muted)}
p,ul,ol{max-width:72ch}
li{margin:.25rem 0}
.table-wrap{overflow-x:auto;margin:1rem 0}
table{border-collapse:collapse;font-size:.92rem;min-width:60%}
th,td{border-bottom:1px solid var(--line);padding:.45rem .7rem;vertical-align:top}
th{font-weight:600;background:var(--code)}
.code{margin:1rem 0;border:1px solid var(--line);border-radius:10px;overflow:hidden;background:var(--code)}
.code-head{display:flex;justify-content:space-between;align-items:center;padding:.3rem .5rem .3rem .8rem;
font-size:.75rem;color:var(--muted);border-bottom:1px solid var(--line);text-transform:lowercase}
.code pre{margin:0;padding:.8rem 1rem;overflow-x:auto;font:.85rem/1.55 var(--mono);tab-size:4;font-variant-ligatures:none}
.code pre code{background:none;padding:0;font-size:inherit;overflow-wrap:normal}
.code.out{background:var(--outbg);border-color:var(--outbg)}
.code.out pre{color:var(--outfg)}
.copy{border:1px solid var(--line);background:var(--card);color:var(--fg);border-radius:6px;padding:.15rem .6rem;
font:600 .75rem var(--sans);cursor:pointer}
.copy.ok{background:var(--ok);color:#fff;border-color:var(--ok)}
details{margin:1rem 0;border:1px solid var(--line);border-radius:10px;background:var(--card)}
details>summary{cursor:pointer;padding:.6rem .9rem;font-weight:600;list-style:none;display:flex;align-items:center;gap:.5rem}
details>summary::-webkit-details-marker{display:none}
details>summary::before{content:"";width:.5rem;height:.5rem;border-right:2px solid currentColor;border-bottom:2px solid currentColor;
transform:rotate(-45deg);transition:transform .15s;flex:none}
details[open]>summary::before{transform:rotate(45deg)}
details>*:not(summary){margin-left:.9rem;margin-right:.9rem}
details>.code{margin:.25rem .9rem .9rem}
details.out>summary{color:var(--ok)}
details.fix>summary{color:var(--trap)}
details.ans>summary{color:var(--try)}
details>p:last-child,details>ul:last-child{margin-bottom:.9rem}
.alert{margin:1.1rem 0;padding:.75rem 1rem;border-radius:10px;border-left:4px solid}
.alert p{margin:.3rem 0}
.alert-label{font-size:.75rem;font-weight:700;letter-spacing:.04em;text-transform:uppercase}
.alert.note{background:var(--note-soft);border-color:var(--note)}.alert.note .alert-label{color:var(--note)}
.alert.check{background:var(--ok-soft);border-color:var(--ok)}.alert.check .alert-label{color:var(--ok)}
.alert.try{background:var(--try-soft);border-color:var(--try)}.alert.try .alert-label{color:var(--try)}
.alert.trap{background:var(--trap-soft);border-color:var(--trap)}.alert.trap .alert-label{color:var(--trap)}
.done{display:inline-flex;align-items:center;gap:.5rem;margin:1rem 0 0;padding:.5rem .9rem;border:1px dashed var(--line);
border-radius:999px;cursor:pointer;font-size:.92rem;color:var(--muted)}
.done input{width:1.05rem;height:1.05rem;accent-color:var(--ok)}
.done:has(input:checked){border-style:solid;border-color:var(--ok);color:var(--ok);background:var(--ok-soft)}
footer{color:var(--muted);font-size:.85rem;padding-top:2rem}
@media (max-width:860px){
#navtoggle{display:inline-block}
.layout{display:block}
nav.side{position:fixed;top:3.1rem;left:0;right:0;height:auto;max-height:70vh;background:var(--bg);z-index:15;
border-right:0;border-bottom:1px solid var(--line);box-shadow:0 10px 30px rgba(0,0,0,.15);display:none}
body.nav-open nav.side{display:block}
main{padding:1rem 1.1rem 4rem}
h1{font-size:1.6rem}
.bar{width:60px}
.progress .ptext{display:none}
}
@media print{.topbar,nav.side,.copy,.done{display:none}.layout{display:block}details{border:0}details>*{display:block}}
"""

JS = r"""
(function(){
  var KEY = 'otb-codelab-done', TKEY = 'otb-codelab-theme';
  var root = document.documentElement;
  function store(k, v){ try { if (v === undefined) return localStorage.getItem(k); localStorage.setItem(k, v); } catch (e) { return null; } }
  // theme
  var t = store(TKEY); if (t) root.setAttribute('data-theme', t);
  document.getElementById('theme').addEventListener('click', function(){
    var dark = root.getAttribute('data-theme') ? root.getAttribute('data-theme') === 'dark'
             : matchMedia('(prefers-color-scheme: dark)').matches;
    var next = dark ? 'light' : 'dark'; root.setAttribute('data-theme', next); store(TKEY, next);
  });
  // mobile nav
  document.getElementById('navtoggle').addEventListener('click', function(){
    var open = document.body.classList.toggle('nav-open'); this.setAttribute('aria-expanded', open);
  });
  document.querySelectorAll('nav.side a').forEach(function(a){
    a.addEventListener('click', function(){ document.body.classList.remove('nav-open'); });
  });
  // progress
  var done = {}; try { done = JSON.parse(store(KEY) || '{}') || {}; } catch (e) {}
  var boxes = document.querySelectorAll('input[data-step]');
  function paint(){
    var n = 0;
    boxes.forEach(function(b){
      var s = b.getAttribute('data-step'); b.checked = !!done[s]; if (done[s]) n++;
      var a = document.querySelector('nav.side a[data-sec="' + s + '"]'); if (a) a.classList.toggle('is-done', !!done[s]);
    });
    document.querySelector('.bar span').style.width = (100 * n / boxes.length) + '%';
    document.querySelector('.ptext').textContent = n + ' of ' + boxes.length + ' steps';
    document.querySelector('.bar').setAttribute('aria-valuenow', n);
  }
  boxes.forEach(function(b){ b.addEventListener('change', function(){
    done[b.getAttribute('data-step')] = b.checked; store(KEY, JSON.stringify(done)); paint();
  }); });
  paint();
  // copy buttons
  document.querySelectorAll('.copy').forEach(function(btn){
    btn.addEventListener('click', function(){
      var text = btn.closest('.code').querySelector('code').innerText;
      function ok(){ btn.textContent = 'Copied'; btn.classList.add('ok');
        setTimeout(function(){ btn.textContent = 'Copy'; btn.classList.remove('ok'); }, 1400); }
      if (navigator.clipboard && window.isSecureContext) { navigator.clipboard.writeText(text).then(ok); }
      else { var ta = document.createElement('textarea'); ta.value = text; document.body.appendChild(ta);
             ta.select(); try { document.execCommand('copy'); ok(); } catch (e) {} ta.remove(); }
    });
  });
  // highlight the section in view
  var links = {}; document.querySelectorAll('nav.side a').forEach(function(a){ links[a.getAttribute('data-sec')] = a; });
  if ('IntersectionObserver' in window) {
    var io = new IntersectionObserver(function(es){
      es.forEach(function(e){ if (e.isIntersecting) {
        Object.keys(links).forEach(function(k){ links[k].classList.remove('active'); });
        var a = links[e.target.getAttribute('data-sec')]; if (a) a.classList.add('active');
      } });
    }, { rootMargin: '-20% 0px -70% 0px' });
    document.querySelectorAll('section[data-sec]').forEach(function(s){ io.observe(s); });
  }
})();
"""

TEMPLATE = """<!DOCTYPE html>
<!-- Generated from README.md by build_html.py. Do not edit by hand: edit README.md and rebuild. -->
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="light dark">
<meta name="description" content="A 70-minute QNX 8.0 codelab: pulses, shared memory, a resource manager, a supervisor and priority inheritance, with every output captured on the target.">
<title>{title}</title>
<link rel="icon" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'%3E%3Cpath d='M2 12h5l2-6 4 12 2-6h7' fill='none' stroke='%23c8243b' stroke-width='2.4' stroke-linecap='round' stroke-linejoin='round'/%3E%3C/svg%3E">
<style>{css}</style>
</head>
<body id="top">
<div class="topbar">
  <button class="iconbtn" id="navtoggle" type="button" aria-expanded="false" aria-controls="sidenav">Steps</button>
  <div class="brand"><svg width="20" height="16" viewBox="0 0 24 20" aria-hidden="true"><path d="M1 10h5l2-6 4 12 2-6h9" fill="none" stroke="currentColor" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round" style="color:var(--accent)"/></svg>QNX 8.0 codelab</div>
  <div class="progress"><span class="ptext">0 of {nsteps} steps</span><div class="bar" role="progressbar" aria-label="Steps finished" aria-valuemin="0" aria-valuemax="{nsteps}" aria-valuenow="0"><span></span></div></div>
  <button class="iconbtn" id="theme" type="button" aria-label="Switch light or dark mode">◐</button>
</div>
<div class="layout">
<nav class="side" id="sidenav" aria-label="Codelab sections"><ol>
{nav}
</ol></nav>
<main>
<h1>{h1}</h1>
{body}
<footer>Generated from <a href="https://github.com/jemimamanwana/onthebeat/blob/main/docs/codelab/README.md">README.md</a>. Apache-2.0.</footer>
</main>
</div>
<script>{js}</script>
</body>
</html>
"""


def main() -> int:
    page = build()
    if "--check" in sys.argv:
        if not OUT.exists() or OUT.read_text(encoding="utf-8") != page:
            print("docs/codelab/index.html is out of date: run python3 docs/codelab/build_html.py")
            return 1
        print("docs/codelab/index.html is up to date")
        return 0
    OUT.write_text(page, encoding="utf-8", newline="\n")
    print(f"wrote {OUT.relative_to(HERE.parent.parent)} ({len(page) // 1024} KiB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
