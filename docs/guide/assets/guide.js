// Rowan User Guide: theme, navigation, search and copy buttons.
(function () {
  "use strict";
  var root = document.documentElement;

  function stored(key) { try { return localStorage.getItem(key); } catch (e) { return null; } }
  function store(key, value) { try { if (value) localStorage.setItem(key, value); else localStorage.removeItem(key); } catch (e) {} }

  // Theme: Auto follows Windows; Light and Dark are kept for next time.
  var themeButton = document.getElementById("theme-toggle");
  var dark = window.matchMedia ? window.matchMedia("(prefers-color-scheme: dark)") : null;
  var printing = false;

  function effectiveTheme() {
    var chosen = root.getAttribute("data-theme");
    if (printing) return "light";
    if (chosen === "light" || chosen === "dark") return chosen;
    return dark && dark.matches ? "dark" : "light";
  }
  // Pictures pick their dark source by media query; a chosen theme overrides it.
  function syncPictures() {
    var theme = effectiveTheme();
    var sources = document.querySelectorAll("picture source[data-dark]");
    for (var i = 0; i < sources.length; i++) sources[i].media = theme === "dark" ? "all" : "not all";
  }
  function labelTheme() {
    if (!themeButton) return;
    var chosen = root.getAttribute("data-theme") || "auto";
    var names = { auto: "Appearance: Automatic", light: "Appearance: Light", dark: "Appearance: Dark" };
    themeButton.setAttribute("aria-label", names[chosen] + ". Click to change.");
    themeButton.setAttribute("title", names[chosen]);
    themeButton.setAttribute("data-mode", chosen);
  }
  if (themeButton) {
    themeButton.addEventListener("click", function () {
      var order = ["auto", "light", "dark"];
      var now = root.getAttribute("data-theme") || "auto";
      var next = order[(order.indexOf(now) + 1) % order.length];
      if (next === "auto") root.removeAttribute("data-theme"); else root.setAttribute("data-theme", next);
      store("rowan-guide-theme", next === "auto" ? null : next);
      labelTheme();
      syncPictures();
    });
  }
  if (dark && dark.addEventListener) dark.addEventListener("change", syncPictures);
  window.addEventListener("beforeprint", function () { printing = true; syncPictures(); });
  window.addEventListener("afterprint", function () { printing = false; syncPictures(); });
  if (window.matchMedia) {
    var printQuery = window.matchMedia("print");
    if (printQuery.addEventListener) printQuery.addEventListener("change", function (e) { printing = e.matches; syncPictures(); });
  }
  labelTheme();
  syncPictures();

  // Phone and tablet: the sidebar slides in as a menu.
  var menuButton = document.getElementById("menu-toggle");
  var scrim = document.getElementById("scrim");
  function setNav(open) {
    document.body.classList.toggle("nav-open", open);
    if (menuButton) menuButton.setAttribute("aria-expanded", open ? "true" : "false");
    if (scrim) scrim.hidden = !open;
  }
  if (menuButton) menuButton.addEventListener("click", function () { setNav(!document.body.classList.contains("nav-open")); });
  if (scrim) scrim.addEventListener("click", function () { setNav(false); });
  document.addEventListener("keydown", function (e) { if (e.key === "Escape" && document.body.classList.contains("nav-open")) { setNav(false); if (menuButton) menuButton.focus(); } });
  var sideLinks = document.querySelectorAll(".sidebar a");
  for (var s = 0; s < sideLinks.length; s++) sideLinks[s].addEventListener("click", function () { setNav(false); });

  // Copy buttons on code blocks.
  var blocks = document.querySelectorAll(".code");
  for (var b = 0; b < blocks.length; b++) {
    (function (block) {
      var pre = block.querySelector("pre");
      if (!pre || !navigator.clipboard) return;
      var button = document.createElement("button");
      button.type = "button";
      button.className = "copy";
      button.textContent = "Copy";
      button.setAttribute("aria-label", "Copy code");
      button.addEventListener("click", function () {
        navigator.clipboard.writeText(pre.innerText.replace(/\n$/, "")).then(function () {
          button.textContent = "Copied";
          button.classList.add("done");
          setTimeout(function () { button.textContent = "Copy"; button.classList.remove("done"); }, 1600);
        });
      });
      block.appendChild(button);
    })(blocks[b]);
  }

  // The section in view lights up in the sidebar and On This Page.
  var headings = Array.prototype.slice.call(document.querySelectorAll("main h2[id], main h3[id]"));
  var tocLinks = document.querySelectorAll(".toc a, .sidebar .sections a");
  function spy() {
    var current = null;
    var line = 110;
    for (var i = 0; i < headings.length; i++) {
      if (headings[i].getBoundingClientRect().top - line <= 0) current = headings[i]; else break;
    }
    var currentH2 = current;
    while (currentH2 && currentH2.tagName !== "H2") {
      var idx = headings.indexOf(currentH2) - 1;
      currentH2 = idx >= 0 ? headings[idx] : null;
    }
    for (var j = 0; j < tocLinks.length; j++) {
      var id = tocLinks[j].getAttribute("href").split("#")[1];
      var inToc = tocLinks[j].closest(".toc");
      var on = current && (inToc ? id === current.id : currentH2 && id === currentH2.id);
      tocLinks[j].classList.toggle("active", !!on);
    }
  }
  if (headings.length && tocLinks.length) {
    var ticking = false;
    window.addEventListener("scroll", function () {
      if (!ticking) { ticking = true; requestAnimationFrame(function () { ticking = false; spy(); }); }
    }, { passive: true });
    spy();
  }

  // Search across every chapter, from the prebuilt index.
  var input = document.getElementById("search-input");
  var list = document.getElementById("search-results");
  var index = window.ROWAN_GUIDE_INDEX || [];
  var base = document.body.getAttribute("data-base") || "";
  var picked = -1;

  function escapeHtml(text) { return text.replace(/[&<>"]/g, function (c) { return { "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]; }); }
  function fold(text) { return text.toLowerCase().normalize("NFD").replace(/[̀-ͯ]/g, ""); }
  function highlight(text, words) {
    var out = escapeHtml(text);
    words.forEach(function (w) {
      if (w.length < 2) return;
      out = out.replace(new RegExp("(" + w.replace(/[.*+?^${}()|[\]\\]/g, "\\$&") + ")", "ig"), "<mark>$1</mark>");
    });
    return out;
  }
  function snippet(text, words) {
    var lower = fold(text);
    var at = -1;
    for (var i = 0; i < words.length && at < 0; i++) at = lower.indexOf(words[i]);
    if (at < 0) return text.slice(0, 120) + (text.length > 120 ? "…" : "");
    var start = Math.max(0, at - 50);
    var piece = text.slice(start, start + 140);
    return (start > 0 ? "…" : "") + piece + (start + 140 < text.length ? "…" : "");
  }
  function search(query) {
    var words = fold(query).split(/\s+/).filter(Boolean);
    if (!words.length) return [];
    var results = [];
    for (var i = 0; i < index.length; i++) {
      var e = index[i];
      var title = fold(e.t), body = fold(e.x), keys = fold(e.k || "");
      var score = 0, ok = true;
      for (var w = 0; w < words.length; w++) {
        var word = words[w];
        var inTitle = title.indexOf(word) >= 0, inKeys = keys.indexOf(word) >= 0, inBody = body.indexOf(word) >= 0;
        if (!inTitle && !inBody && !inKeys) { ok = false; break; }
        score += (inTitle ? 10 : 0) + (inKeys ? 6 : 0) + (inBody ? 1 : 0);
        if (title.indexOf(word) === 0) score += 4;
      }
      if (ok) results.push({ e: e, score: score + (e.l === 2 ? 1 : 0) });
    }
    results.sort(function (a, b) { return b.score - a.score; });
    return results.slice(0, 12).map(function (r) { return r.e; });
  }
  function render(query) {
    var words = fold(query).split(/\s+/).filter(Boolean);
    var hits = search(query);
    picked = -1;
    if (!query.trim()) { list.hidden = true; input.setAttribute("aria-expanded", "false"); return; }
    if (!hits.length) {
      list.innerHTML = '<li class="r-empty">No results for “' + escapeHtml(query.trim()) + '”</li>';
    } else {
      list.innerHTML = hits.map(function (e, i) {
        return '<li role="presentation"><a role="option" id="sr-' + i + '" href="' + base + e.u + '">' +
          '<span class="r-title">' + highlight(e.t, words) + '</span>' +
          '<span class="r-chapter">' + escapeHtml(e.c) + '</span>' +
          '<span class="r-snippet">' + highlight(snippet(e.x, words), words) + '</span></a></li>';
      }).join("");
    }
    list.hidden = false;
    input.setAttribute("aria-expanded", "true");
  }
  function move(step) {
    var options = list.querySelectorAll("a[role=option]");
    if (!options.length) return;
    picked = (picked + step + options.length) % options.length;
    for (var i = 0; i < options.length; i++) options[i].setAttribute("aria-selected", i === picked ? "true" : "false");
    input.setAttribute("aria-activedescendant", options[picked].id);
    options[picked].scrollIntoView({ block: "nearest" });
  }
  if (input && list) {
    input.addEventListener("input", function () { render(input.value); });
    input.addEventListener("focus", function () { if (input.value.trim()) render(input.value); });
    input.addEventListener("keydown", function (e) {
      if (e.key === "ArrowDown") { e.preventDefault(); move(1); }
      else if (e.key === "ArrowUp") { e.preventDefault(); move(-1); }
      else if (e.key === "Enter") {
        var options = list.querySelectorAll("a[role=option]");
        var target = options[picked >= 0 ? picked : 0];
        if (target) { e.preventDefault(); window.location.href = target.href; list.hidden = true; }
      } else if (e.key === "Escape") { input.value = ""; list.hidden = true; input.blur(); }
    });
    document.addEventListener("click", function (e) { if (!e.target.closest(".search")) list.hidden = true; });
    document.addEventListener("keydown", function (e) {
      var typing = /input|textarea|select/i.test(document.activeElement.tagName);
      if (!typing && (e.key === "/" || ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "k"))) { e.preventDefault(); input.focus(); input.select(); }
    });
  }
})();
