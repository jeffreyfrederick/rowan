"""Builds the user guide in docs/guide from the chapter sources in docs/guide/src.

    python tools/guide.py          build every page, the search index and the print page
    python tools/guide.py --check  build, then check every link, anchor and image

The built pages are committed, so the guide opens straight from disk with no build.
In a source file:
    [[Ctrl+Shift+S]]                       keycaps
    {{fig name|alt text|caption}}          a light and dark screenshot (images/name-light.webp, -dark.webp)
    {{fig name|alt|caption|narrow}}        narrow or small for a cropped one
    {{note: ...}} {{tip: ...}} {{important: ...}} {{caution: ...}}
    <pre class="sql">...</pre>            highlighted, with a copy button
"""
import html
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent / "docs" / "guide"
SRC = ROOT / "src"
YEAR = 2026
AUTHOR = "Jeffrey Scott Frederick"
LICENSE = "Licensed under MIT or Apache-2.0."

# slug, title, card text, icon
CHAPTERS = [
    ("get-started", "Get started", "What Rowan is, installing it, and a tour of the window.", "play"),
    ("connections", "Connections", "Connect to a server, with SSL, SSH, tags and groups.", "plug"),
    ("workspace", "The workspace", "Toolbar, tabs, sidebars, panes and windows.", "layout"),
    ("browse-data", "Browse data", "Page, sort, filter and inspect the rows of a table.", "table"),
    ("edit-data", "Edit data", "Stage changes, preview the SQL, then commit.", "pencil"),
    ("structure", "Structure", "Columns, keys, indexes, triggers and other objects.", "columns"),
    ("sql-editor", "Write SQL", "The editor, results, charts, autocomplete and saved queries.", "code"),
    ("safety", "Stay safe", "Safe Mode, read-only connections and the passcode lock.", "shield"),
    ("tools", "Tools", "Processes, users, diagrams, backup, import, export and metrics.", "wrench"),
    ("settings", "Settings", "Every option, what it does, and where to find it.", "gear"),
    ("shortcuts", "Keyboard shortcuts", "The complete keymap, grouped by area.", "keyboard"),
    ("troubleshooting", "Troubleshooting and FAQ", "Connection errors, files, performance and reporting a bug.", "help"),
    ("about", "About Rowan", "Version, licenses and credits.", "info"),
]

ICONS = {
    "play": '<circle cx="12" cy="12" r="9"/><path d="m10 8 6 4-6 4z"/>',
    "plug": '<path d="M12 22v-5"/><path d="M9 8V2"/><path d="M15 8V2"/><path d="M18 8v5a6 6 0 0 1-12 0V8z"/>',
    "layout": '<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M3 9h18"/><path d="M9 21V9"/>',
    "table": '<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M3 9h18M3 15h18M12 3v18"/>',
    "pencil": '<path d="M17 3a2.85 2.83 0 1 1 4 4L7.5 20.5 2 22l1.5-5.5z"/><path d="m15 5 4 4"/>',
    "columns": '<rect x="3" y="3" width="18" height="18" rx="2"/><path d="M9 3v18M15 3v18"/>',
    "code": '<path d="m16 18 6-6-6-6"/><path d="m8 6-6 6 6 6"/>',
    "shield": '<path d="M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.17 1.17 0 0 1 1.52 0C14.51 3.81 17 5 19 5a1 1 0 0 1 1 1z"/><path d="m9 12 2 2 4-4"/>',
    "wrench": '<path d="M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.77-3.77a6 6 0 0 1-7.94 7.94l-6.91 6.91a2.12 2.12 0 0 1-3-3l6.91-6.91a6 6 0 0 1 7.94-7.94z"/>',
    "gear": '<circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 0 1-4 0v-.09A1.65 1.65 0 0 0 9 19.4a1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06A1.65 1.65 0 0 0 4.6 15a1.65 1.65 0 0 0-1.51-1H3a2 2 0 0 1 0-4h.09A1.65 1.65 0 0 0 4.6 9a1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06A1.65 1.65 0 0 0 9 4.6a1.65 1.65 0 0 0 1-1.51V3a2 2 0 0 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06A1.65 1.65 0 0 0 19.4 9a1.65 1.65 0 0 0 1.51 1H21a2 2 0 0 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"/>',
    "keyboard": '<rect x="2" y="5" width="20" height="14" rx="2"/><path d="M6 9h.01M10 9h.01M14 9h.01M18 9h.01M6 13h.01M18 13h.01M10 13h4M7 16h10"/>',
    "help": '<circle cx="12" cy="12" r="9"/><path d="M9.1 9a3 3 0 0 1 5.8 1c0 2-3 3-3 3"/><path d="M12 17h.01"/>',
    "info": '<circle cx="12" cy="12" r="9"/><path d="M12 16v-4M12 8h.01"/>',
    "search": '<circle cx="11" cy="11" r="7"/><path d="m20 20-3.5-3.5"/>',
    "menu": '<path d="M4 6h16M4 12h16M4 18h16"/>',
    "theme": '<circle cx="12" cy="12" r="9"/><path d="M12 3a9 9 0 0 0 0 18z" fill="currentColor"/>',
    "print": '<path d="M6 9V2h12v7"/><path d="M6 18H4a2 2 0 0 1-2-2v-5a2 2 0 0 1 2-2h16a2 2 0 0 1 2 2v5a2 2 0 0 1-2 2h-2"/><rect x="6" y="14" width="12" height="8"/>',
    "home": '<path d="m3 10 9-7 9 7v10a1 1 0 0 1-1 1h-5v-6H9v6H4a1 1 0 0 1-1-1z"/>',
}


def icon(name, size=18):
    return (f'<svg viewBox="0 0 24 24" width="{size}" height="{size}" fill="none" stroke="currentColor" '
            f'stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">{ICONS[name]}</svg>')


def slugify(text):
    text = re.sub(r"<[^>]+>", "", text)
    text = html.unescape(text).lower()
    text = re.sub(r"[^a-z0-9]+", "-", text).strip("-")
    return text


def strip_tags(text):
    text = re.sub(r"<(script|style)[^>]*>.*?</\1>", " ", text, flags=re.S)
    text = re.sub(r"<[^>]+>", " ", text)
    return re.sub(r"\s+", " ", html.unescape(text)).strip()


# Keycaps --------------------------------------------------------------------
def keycaps(combo):
    parts = []
    for i, k in enumerate(re.split(r"(?<=.)\+(?=.)", combo)):
        if i:
            parts.append('<span class="plus" aria-hidden="true">+</span>')
        parts.append(f'<kbd class="key">{html.escape(k)}</kbd>')
    return f'<kbd class="keys" aria-label="{html.escape(combo)}">{"".join(parts)}</kbd>'


# SQL highlighting -----------------------------------------------------------
KEYWORDS = set("""select from where and or not null is in as on join left right inner outer full cross group by order
having limit offset insert into values update set delete returning create table view materialized index unique
primary key foreign references alter add drop column constraint default begin commit rollback with case when then
else end distinct union all exists between like ilike asc desc nulls first last true false grant revoke to schema
function returns language trigger before after for each row execute procedure do explain analyze vacuum show
truncate cascade restart identity if replace interval current_date now count sum avg min max coalesce over
partition window lateral using natural concurrently refresh comment check generated always serial bigint integer
text numeric boolean date timestamptz timestamp jsonb json varchar search_path to""".split())


def highlight_sql(code):
    out = []
    pattern = re.compile(r"(--[^\n]*|/\*.*?\*/)|('(?:[^']|'')*')|(\$[A-Za-z_]+|:[A-Za-z_]\w*|\$\d+)|(\b\d+(?:\.\d+)?\b)|(\"[^\"]*\")|([A-Za-z_][A-Za-z_0-9]*)|(.)", re.S)
    for m in pattern.finditer(code):
        comment, string, param, number, quoted, word, other = m.groups()
        if comment:
            out.append(f'<span class="tok-c">{html.escape(comment)}</span>')
        elif string:
            out.append(f'<span class="tok-s">{html.escape(string)}</span>')
        elif param:
            out.append(f'<span class="tok-n">{html.escape(param)}</span>')
        elif number:
            out.append(f'<span class="tok-n">{number}</span>')
        elif quoted:
            out.append(html.escape(quoted))
        elif word:
            out.append(f'<span class="tok-k">{word}</span>' if word.lower() in KEYWORDS else word)
        else:
            out.append(html.escape(other))
    return "".join(out)


def code_block(m):
    kind, body = m.group(1), m.group(2)
    body = html.unescape(body.strip("\n"))
    inner = highlight_sql(body) if kind == "sql" else html.escape(body)
    label = "SQL" if kind == "sql" else "Text"
    return f'<div class="code"><pre aria-label="{label}"><code>{inner}</code></pre></div>'


# Figures --------------------------------------------------------------------
def image_size(path):
    try:
        from PIL import Image
        with Image.open(path) as im:
            return im.size
    except Exception:
        return None


def figure(m, prefix, eager):
    fields = [f.strip() for f in m.group(1).split("|")]
    name, alt, caption = fields[0], fields[1], fields[2]
    cls = fields[3] if len(fields) > 3 else ""
    light = f"images/{name}-light.webp"
    dark = f"images/{name}-dark.webp"
    size = image_size(ROOT / light)
    dims = f' width="{size[0]}" height="{size[1]}"' if size else ""
    loading = "eager" if eager else "lazy"
    has_dark = (ROOT / dark).exists()
    source = (f'<source data-dark srcset="{prefix}{dark}" media="(prefers-color-scheme: dark)">' if has_dark else "")
    klass = f' class="{cls}"' if cls else ""
    # Never wider than the shot itself, so a crop isn't blown up past its pixels.
    style = f' style="--w: {size[0] + 2}px"' if size else ""
    return (f'<figure{klass}{style}><span class="frame"><picture>{source}'
            f'<img src="{prefix}{light}" alt="{html.escape(alt, quote=True)}"{dims} loading="{loading}" decoding="async"></picture></span>'
            f'<figcaption>{caption}</figcaption></figure>')


CALLOUT_LABELS = {"note": "Note", "tip": "Tip", "important": "Important", "caution": "Caution"}


def callout(m):
    kind, body = m.group(1), m.group(2).strip()
    if not body.startswith("<"):
        body = f"<p>{body}</p>"
    return f'<div class="callout {kind}" role="note"><span class="label">{CALLOUT_LABELS[kind]}</span>{body}</div>'


def expand(source, prefix="", eager=False):
    text = re.sub(r'<pre class="(sql|text)">(.*?)</pre>', code_block, source, flags=re.S)
    text = re.sub(r"\{\{fig ([^}]*)\}\}", lambda m: figure(m, prefix, eager), text)
    text = re.sub(r"\{\{(note|tip|important|caution):(.*?)\}\}", callout, text, flags=re.S)
    text = re.sub(r"\[\[(.+?)\]\](?!\])", lambda m: keycaps(m.group(1)), text)
    # A link that already reads as its address doesn't print it twice.
    text = re.sub(r'<a href="(https?://([^/"]+)/?)">\2</a>', r'<a class="bare" href="\1">\2</a>', text)

    # Ids and anchors on every section heading.
    def head(m):
        level, attrs, inner = m.group(1), m.group(2), m.group(3)
        idm = re.search(r'id="([^"]+)"', attrs)
        hid = idm.group(1) if idm else slugify(inner)
        attrs = attrs if idm else f'{attrs} id="{hid}"'
        anchor = f'<a class="anchor" href="#{hid}" aria-label="Link to this section">#</a>'
        return f"<h{level}{attrs}>{inner}{anchor}</h{level}>"
    text = re.sub(r"<h([23])([^>]*)>(.*?)</h\1>", head, text, flags=re.S)
    return text


def headings(text):
    found = []
    for m in re.finditer(r'<h([23])[^>]*id="([^"]+)"[^>]*>(.*?)</h\1>', text, flags=re.S):
        title = strip_tags(re.sub(r'<a class="anchor".*?</a>', "", m.group(3)))
        found.append((int(m.group(1)), m.group(2), title))
    return found


# Page chrome ----------------------------------------------------------------
def head_html(title, description, extra_class=""):
    return f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{html.escape(title)}</title>
<meta name="description" content="{html.escape(description, quote=True)}">
<meta name="author" content="{AUTHOR}">
<meta name="color-scheme" content="light dark">
<meta name="theme-color" content="#FFFFFF" media="(prefers-color-scheme: light)">
<meta name="theme-color" content="#1E1E1E" media="(prefers-color-scheme: dark)">
<link rel="icon" type="image/png" sizes="32x32" href="assets/rowan-32.png">
<link rel="icon" type="image/png" sizes="64x64" href="assets/rowan-64.png">
<link rel="apple-touch-icon" href="assets/rowan-256.png">
<link rel="stylesheet" href="assets/guide.css">
<script>try{{var t=localStorage.getItem("rowan-guide-theme");if(t==="light"||t==="dark")document.documentElement.setAttribute("data-theme",t)}}catch(e){{}}</script>
</head>
<body class="{extra_class}">
<a class="skip-link" href="#main">Skip to content</a>
<header class="topbar">
  <button class="icon-button menu-button" id="menu-toggle" type="button" aria-label="Chapters" aria-expanded="false" aria-controls="sidebar">{icon("menu")}</button>
  <a class="brand" href="index.html"><img src="assets/rowan-64.png" alt="" width="28" height="28"><span>Rowan <span class="brand-sub">User Guide</span></span></a>
  <span class="spacer"></span>
  <div class="search" role="search">
    {icon("search", 16)}
    <label class="visually-hidden" for="search-input">Search the guide</label>
    <input id="search-input" type="search" placeholder="Search" autocomplete="off" spellcheck="false" role="combobox" aria-expanded="false" aria-controls="search-results" aria-autocomplete="list">
    <ul id="search-results" class="search-results" role="listbox" aria-label="Search results" hidden></ul>
  </div>
  <a class="icon-button no-print" href="print.html" aria-label="Print the guide" title="Print the guide">{icon("print")}</a>
  <button class="icon-button" id="theme-toggle" type="button" aria-label="Appearance">{icon("theme")}</button>
</header>
"""


def sidebar_html(current, sections):
    items = []
    for i, (slug, title, _, _) in enumerate(CHAPTERS, 1):
        cur = slug == current
        attrs = ' aria-current="page"' if cur else ""
        sub = ""
        if cur and sections:
            links = "".join(f'<li><a href="#{hid}">{html.escape(t)}</a></li>' for lvl, hid, t in sections if lvl == 2)
            sub = f'<ol class="sections">{links}</ol>'
        items.append(f'<li class="chapter{" current" if cur else ""}"><a href="{slug}.html"{attrs}>'
                     f'<span class="num">{i}</span><span>{html.escape(title)}</span></a>{sub}</li>')
    return f"""<div class="scrim" id="scrim" hidden></div>
<nav class="sidebar" id="sidebar" aria-label="Chapters">
  <div class="side-title">Rowan User Guide</div>
  <ol>{"".join(items)}</ol>
  <div class="side-foot">
    <a href="index.html">{icon("home", 15)}Guide home</a>
    <a href="print.html">{icon("print", 15)}Print the guide</a>
  </div>
</nav>
"""


def toc_html(sections):
    if not sections:
        return ""
    rows = "".join(f'<li class="h{lvl}"><a href="#{hid}">{html.escape(t)}</a></li>' for lvl, hid, t in sections)
    return f'<aside class="toc" aria-label="On this page"><h2>On this page</h2><ol>{rows}</ol></aside>'


def foot_html():
    return (f'<footer class="page-foot"><p>Copyright © {YEAR} {AUTHOR}. {LICENSE} '
            f'<a href="about.html">About Rowan</a> · <a href="https://jeffreyscottfrederick.com/rowan">jeffreyscottfrederick.com/rowan</a></p></footer>')


def scripts_html():
    return '<script src="assets/search-index.js"></script>\n<script src="assets/guide.js"></script>\n</body>\n</html>\n'


def read_source(slug):
    return (SRC / f"{slug}.html").read_text(encoding="utf-8")


def chapter_page(i, slug, title, summary):
    body = expand(read_source(slug))
    sections = headings(body)
    prev_link = next_link = ""
    if i > 0:
        ps, pt = CHAPTERS[i - 1][0], CHAPTERS[i - 1][1]
        prev_link = f'<a class="prev" href="{ps}.html" rel="prev"><span class="dir">Previous</span><span class="t">{html.escape(pt)}</span></a>'
    if i + 1 < len(CHAPTERS):
        ns, nt = CHAPTERS[i + 1][0], CHAPTERS[i + 1][1]
        next_link = f'<a class="next" href="{ns}.html" rel="next"><span class="dir">Next</span><span class="t">{html.escape(nt)}</span></a>'
    page = (head_html(f"{title} · Rowan User Guide", summary) +
            '<div class="layout">\n' + sidebar_html(slug, sections) +
            '<div class="content-wrap">\n<main id="main" tabindex="-1">\n' +
            f'<p class="eyebrow">Chapter {i + 1}</p>\n' + body +
            f'\n<nav class="pager" aria-label="Chapters">{prev_link}{next_link}</nav>\n' + foot_html() +
            '\n</main>\n' + toc_html(sections) + '\n</div>\n</div>\n' + scripts_html())
    (ROOT / f"{slug}.html").write_text(page, encoding="utf-8", newline="\n")
    return body, sections


def home_page():
    body = expand(read_source("index"), eager=True)
    cards = "".join(
        f'<li><a href="{slug}.html"><span class="card-icon">{icon(ic)}</span>'
        f'<span class="card-title">{html.escape(title)}</span><span class="card-text">{html.escape(text)}</span></a></li>'
        for slug, title, text, ic in CHAPTERS if slug != "about")
    body = body.replace("<!-- cards -->", f'<ul class="cards">{cards}</ul><p class="also">Also in this guide: <a href="about.html">About Rowan</a> · <a href="print.html">Print the guide</a></p>')
    page = (head_html("Rowan User Guide", "The official user guide for Rowan, a fast, quiet PostgreSQL client for Windows.", "home") +
            '<div class="layout">\n' + sidebar_html("", []) + '<div class="content-wrap">\n<main id="main" tabindex="-1">\n' +
            body + foot_html() + '\n</main>\n</div>\n</div>\n' + scripts_html())
    (ROOT / "index.html").write_text(page, encoding="utf-8", newline="\n")


def print_page(bodies):
    toc = []
    chapters = []
    for i, (slug, title, _, _) in enumerate(CHAPTERS):
        body, sections = bodies[slug]
        # Ids get the chapter's name, so every chapter's anchors live on one page.
        body = re.sub(r'id="([^"]+)"', lambda m: f'id="{slug}--{m.group(1)}"', body)
        body = re.sub(r'href="#([^"]+)"', lambda m: f'href="#{slug}--{m.group(1)}"', body)
        body = re.sub(r'href="([a-z-]+)\.html#([^"]+)"', lambda m: f'href="#{m.group(1)}--{m.group(2)}"', body)
        body = re.sub(r'href="([a-z-]+)\.html"', lambda m: f'href="#{m.group(1)}"' if m.group(1) in dict((c[0], 1) for c in CHAPTERS) else m.group(0), body)
        body = body.replace('loading="lazy"', 'loading="eager"')
        # Paper takes the light screenshots, whatever the screen's appearance.
        body = re.sub(r'<source data-dark [^>]*>', '', body)
        chapters.append(f'<section class="print-chapter" id="{slug}"><p class="eyebrow">Chapter {i + 1}</p>{body}</section>')
        subs = "".join(f'<li><a href="#{slug}--{hid}">{html.escape(t)}</a></li>' for lvl, hid, t in sections if lvl == 2)
        toc.append(f'<li><a href="#{slug}">{i + 1}. {html.escape(title)}</a><ol>{subs}</ol></li>')
    cover = (f'<section class="print-cover"><img src="assets/rowan-256.png" alt="Rowan logo" width="136" height="136">'
             f'<h1>Rowan User Guide</h1><p class="sub">Rowan for Postgres, for Windows 10 and 11</p>'
             f'<p class="legal">Copyright © {YEAR} {AUTHOR}.<br>{LICENSE}<br>jeffreyscottfrederick.com/rowan</p></section>')
    intro = ('<div class="no-print print-intro"><h1>The whole guide</h1><p class="lead">Every chapter on one page, in order, '
             'ready to print or save as a PDF.</p><p><button class="button" type="button" onclick="window.print()">Print the guide</button></p>'
             '<div class="callout tip" role="note"><span class="label">Tip</span><p>To save it as a PDF, choose <strong>Save as PDF</strong> '
             'or <strong>Microsoft Print to PDF</strong> as the printer. Screenshots print in the light appearance.</p></div></div>')
    page = (head_html("Print the guide · Rowan User Guide", "The whole Rowan User Guide on one page, for printing.", "print-page") +
            '<div class="layout">\n' + sidebar_html("", []) + '<div class="content-wrap">\n<main id="main" tabindex="-1">\n' +
            intro + cover + f'<nav class="print-toc" aria-label="Contents"><h2>Contents</h2><ol>{"".join(toc)}</ol></nav>' +
            "".join(chapters) + '\n</main>\n</div>\n</div>\n' + scripts_html())
    (ROOT / "print.html").write_text(page, encoding="utf-8", newline="\n")


def search_index(bodies):
    entries = []
    for slug, title, _, _ in CHAPTERS:
        body, _ = bodies[slug]
        h1 = re.search(r"<h1[^>]*>(.*?)</h1>", body, flags=re.S)
        parts = re.split(r'(?=<h[23][^>]*id=")', body)
        lead = strip_tags(parts[0])
        entries.append({"t": strip_tags(h1.group(1)) if h1 else title, "c": "Chapter", "u": f"{slug}.html", "l": 1, "x": lead[:400]})
        for part in parts[1:]:
            m = re.match(r'<h([23])[^>]*id="([^"]+)"[^>]*>(.*?)</h\1>', part, flags=re.S)
            if not m:
                continue
            heading = strip_tags(re.sub(r'<a class="anchor".*?</a>', "", m.group(3)))
            text = strip_tags(part[m.end():])
            keys = " ".join(re.findall(r'<kbd class="keys" aria-label="([^"]+)"', part))
            entries.append({"t": heading, "c": title, "u": f"{slug}.html#{m.group(2)}", "l": int(m.group(1)), "x": text[:700], "k": keys})
    js = "// Built by tools/guide.py from the chapter sources.\nwindow.ROWAN_GUIDE_INDEX = " + json.dumps(entries, ensure_ascii=False, separators=(",", ":")) + ";\n"
    (ROOT / "assets" / "search-index.js").write_text(js, encoding="utf-8", newline="\n")


def check():
    problems = []
    pages = sorted(ROOT.glob("*.html"))
    ids = {p.name: set(re.findall(r'id="([^"]+)"', p.read_text(encoding="utf-8"))) for p in pages}
    for p in pages:
        text = p.read_text(encoding="utf-8")
        for ref in re.findall(r'(?:href|src|srcset)="([^"]+)"', text):
            if ref.startswith(("http://", "https://", "mailto:")):
                continue
            path, _, anchor = ref.partition("#")
            target = p.name if not path else path
            if path and not (ROOT / path).exists():
                problems.append(f"{p.name}: missing {ref}")
            elif anchor and target.endswith(".html") and anchor not in ids.get(target, set()):
                problems.append(f"{p.name}: no anchor {ref}")
        for tag in re.findall(r"<img [^>]*>", text):
            if 'alt="' not in tag:
                problems.append(f"{p.name}: image without alt: {tag[:80]}")
        for bad in re.findall(r"\{\{[^}]*\}\}|\[\[[^\]]*\]\]", text):
            problems.append(f"{p.name}: unexpanded {bad[:60]}")
    return problems


def main():
    bodies = {}
    for i, (slug, title, summary, _) in enumerate(CHAPTERS):
        bodies[slug] = chapter_page(i, slug, title, summary)
    home_page()
    print_page(bodies)
    search_index(bodies)
    if "--check" in sys.argv:
        problems = check()
        for line in problems:
            print(line)
        print(f"{len(problems)} problems")
        return 1 if problems else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
