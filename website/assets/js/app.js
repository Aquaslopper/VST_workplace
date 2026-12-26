/* AquaSlopper website — catalogue renderer.
   Data: window.AQUASLOPPER_DATA (assets/js/plugins-data.js).
   Features: live search (names, blurbs, parameter rows), type/manual filters,
   sorting, per-plugin expandable parameter guides, deep links (#plugin-id),
   screenshot fallbacks to local panel artwork. */
(function () {
  "use strict";

  var DATA = window.AQUASLOPPER_DATA;
  if (!DATA || !DATA.plugins) return;

  function esc(s) {
    return String(s == null ? "" : s)
      .replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
      .replace(/"/g, "&quot;").replace(/'/g, "&#39;");
  }
  function fmtDate(iso) {
    if (!iso) return "—";
    var months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
    var d = String(iso).split("-");
    return parseInt(d[2], 10) + " " + months[parseInt(d[1], 10) - 1] + " " + d[0];
  }
  function paramRows(p) {
    return p.sections.reduce(function (a, s) { return a + s.rows.length; }, 0);
  }

  var released = DATA.plugins.filter(function (p) { return p.released !== false; });

  /* ---------- hero stats (live from the data, static HTML is the fallback) ---------- */
  var statsEl = document.getElementById("hero-stats");
  if (statsEl) {
    var manuals = released.filter(function (p) { return !!p.manual; }).length;
    var rows = released.reduce(function (a, p) { return a + paramRows(p); }, 0);
    var tags = {};
    released.forEach(function (p) { tags[p.release] = true; });
    statsEl.innerHTML =
      '<div class="stat"><b>' + released.length + '</b><span>Released plugins</span></div>' +
      '<div class="stat"><b>' + Object.keys(tags).length + '</b><span>GitHub releases</span></div>' +
      '<div class="stat"><b>' + manuals + '</b><span>PDF manuals</span></div>' +
      '<div class="stat"><b>' + rows + '</b><span>Documented parameters</span></div>';
  }
  var countEl = document.getElementById("catalogue-count");
  if (countEl) {
    var relTags = released.map(function (p) { return p.release; });
    countEl.textContent = released.length + " plugins · releases " + relTags[relTags.length - 1] + "–" + relTags[0];
  }

  /* ---------- hero featured panel from the newest release ---------- */
  var featured = released.slice().sort(function (a, b) {
    return String(b.published || "").localeCompare(String(a.published || ""));
  })[0];
  var featuredEl = document.getElementById("featured-panel");
  if (featuredEl && featured && featured.download) {
    var manualBtn = featured.manual
      ? '<a class="btn btn-manual" href="' + esc(featured.manual.url) + '">▤ Manual (PDF) <small>' + esc(featured.manual.sizeMB) + "</small></a>"
      : "";
    featuredEl.innerHTML =
      '<div class="panel-frame">' +
        '<img class="shot" src="' + esc(featured.image) + '" alt="' + esc(featured.name) + " editor screenshot" +
          '" data-fallback="' + esc(featured.imageFallback) + '">' +
        '<div class="featured-meta">' +
          '<span class="badge-latest">Latest · ' + esc(featured.release) + "</span>" +
          '<span class="fname">' + esc(featured.name) + "</span>" +
          '<span class="fsub">' + esc(featured.tagline) + "</span>" +
          '<a class="btn btn-primary" href="' + esc(featured.download.url) + '">↓ Download .7z <small>' + esc(featured.download.sizeMB) + "</small></a>" +
          manualBtn +
        "</div>" +
        '<p class="caption">' + esc(featured.imageLabel) + ' · <a href="#' + esc(featured.id) + '">Full parameter guide ↓</a></p>' +
      "</div>";
  }

  /* ---------- screenshot fallback (capture phase: error events don't bubble) ---------- */
  window.addEventListener("error", function (ev) {
    var t = ev.target;
    if (t && t.tagName === "IMG" && t.dataset && t.dataset.fallback) {
      t.src = t.dataset.fallback;
      delete t.dataset.fallback;
    }
  }, true);

  /* ---------- card rendering ---------- */
  function factsHtml(p) {
    var facts = [];
    facts.push(["Release", esc(p.release) + " — " + esc(p.releaseName)]);
    facts.push(["Published", fmtDate(p.published)]);
    facts.push(["Format", esc(DATA.platform)]);
    if (p.download) {
      facts.push(["Download file", esc(p.download.file) + " · " + esc(p.download.sizeMB) + " · " + p.download.downloads + " download" + (p.download.downloads === 1 ? "" : "s")]);
    } else {
      facts.push(["Download", "Not released yet"]);
    }
    if (p.manual) {
      facts.push(["Manual (PDF)", esc(p.manual.file) + " · " + esc(p.manual.sizeMB) + " · " + p.manual.downloads + " download" + (p.manual.downloads === 1 ? "" : "s")]);
    } else if (p.download) {
      facts.push(["Manual (PDF)", "None shipped with this release"]);
    }
    facts.push(["Source", '<a href="' + esc(p.sourceUrl) + '" target="_blank" rel="noopener">' + esc(p.sourceLabel) + "</a>"]);
    facts.push(["Category", esc(p.kindBadge)]);
    return '<dl class="card-facts">' + facts.map(function (f) {
      return '<div class="fact"><dt>' + esc(f[0]) + "</dt><dd>" + f[1] + "</dd></div>";
    }).join("") + "</dl>";
  }

  function sectionsHtml(p) {
    return p.sections.map(function (s) {
      var rows = s.rows.map(function (r) {
        return "<tr><td class=\"ctl\">" + esc(r[0]) + '</td><td class="rng">' + esc(r[1]) +
               '</td><td>' + esc(r[2]) + "</td></tr>";
      }).join("");
      return "<h4>" + esc(s.title) + "</h4>" +
        (s.note ? '<p class="param-note">' + esc(s.note) + "</p>" : "") +
        '<div class="table-wrap"><table class="params"><thead><tr><th>Control</th><th>Range / default</th><th>What it does</th></tr></thead>' +
        "<tbody>" + rows + "</tbody></table></div>";
    }).join("");
  }

  function cardHtml(p) {
    var isReleased = p.released !== false;
    var manualBadge = p.manual ? '<span class="manual-badge">▤ PDF manual</span>' : "";
    var badges = manualBadge;
    var metaParts = [];
    if (isReleased) {
      metaParts.push("<b>Release " + esc(p.release) + "</b> · " + fmtDate(p.published));
      metaParts.push(DATA.platform);
      if (p.download) metaParts.push(esc(p.download.file) + " · " + esc(p.download.sizeMB));
      if (p.manual) metaParts.push("Manual: " + esc(p.manual.file));
    }
    var actions = "";
    if (p.download) {
      actions += '<a class="btn btn-primary" href="' + esc(p.download.url) + '">↓ Download .7z <small>' + esc(p.download.sizeMB) + "</small></a>";
    } else {
      actions += '<span class="no-download">No download yet — not on the releases page.</span>';
    }
    if (p.manual) {
      actions += '<a class="btn btn-manual" href="' + esc(p.manual.url) + '">▤ Manual (PDF) <small>' + esc(p.manual.sizeMB) + "</small></a>";
    }
    var highlights = p.highlights && p.highlights.length
      ? "<h4>Highlights</h4><ul class=\"highlights\">" + p.highlights.map(function (h) { return "<li>" + esc(h) + "</li>"; }).join("") + "</ul>"
      : "";
    var rows = paramRows(p);
    return (
      '<article class="plugin-card" id="' + esc(p.id) + '" data-kind="' + esc(p.kind) + '" data-manual="' + (p.manual ? "1" : "0") + '">' +
        '<div class="card-main">' +
          '<div class="card-media">' +
            (isReleased ? '<span class="rel-badge">' + esc(p.release) + "</span>" : "") +
            '<img src="' + esc(p.image) + '" alt="' + esc(p.name) + " — " + esc(p.imageLabel) +
              '" loading="lazy" data-fallback="' + esc(p.imageFallback) + '">' +
            '<span class="img-cap">' + esc(p.imageLabel) + "</span>" +
          "</div>" +
          '<div class="card-body">' +
            '<div class="title-row"><h3>' + esc(p.name) + "</h3>" +
              '<span class="kind-badge">' + esc(p.kindBadge) + "</span>" + badges + "</div>" +
            '<p class="tagline">' + esc(p.tagline) + "</p>" +
            '<p class="blurb">' + esc(p.blurb) + "</p>" +
            (p.chips && p.chips.length ? '<ul class="spec-chips">' + p.chips.map(function (c) { return "<li>" + esc(c) + "</li>"; }).join("") + "</ul>" : "") +
            '<p class="meta-line">' + metaParts.join(" · ") + "</p>" +
            '<div class="actions">' + actions + "</div>" +
          "</div>" +
        "</div>" +
        '<button type="button" class="details-toggle" aria-expanded="false" aria-controls="details-' + esc(p.id) + '">' +
          "▾ Full parameter guide" +
          '<span class="count">' + (rows > 0
            ? p.sections.length + " sections · " + rows + " documented controls"
            : "auto-synced from release · guide in preparation") + "</span>" +
          '<span class="chev" aria-hidden="true">⌄</span>' +
        "</button>" +
        '<div class="details-region" id="details-' + esc(p.id) + '" aria-hidden="true">' +
          '<div class="details-inner"><div class="details-content">' +
            highlights +
            sectionsHtml(p) +
            factsHtml(p) +
          "</div></div>" +
        "</div>" +
      "</article>"
    );
  }

  /* ---------- expand / collapse ---------- */
  function setOpen(card, open) {
    if (!card) return;
    var btn = card.querySelector(".details-toggle");
    var region = card.querySelector(".details-region");
    if (!btn || !region) return;
    btn.setAttribute("aria-expanded", open ? "true" : "false");
    region.setAttribute("aria-hidden", open ? "false" : "true");
    region.classList.toggle("open", open);
    btn.firstChild.textContent = open ? "▴ Full parameter guide" : "▾ Full parameter guide";
  }
  function toggleCard(card, open) {
    setOpen(card, open);
    if (open && card.id) {
      try { history.replaceState(null, "", "#" + card.id); } catch (e) { /* file:// etc. */ }
    }
  }
  document.addEventListener("click", function (ev) {
    var btn = ev.target.closest ? ev.target.closest(".details-toggle") : null;
    if (!btn) return;
    var card = btn.closest(".plugin-card");
    toggleCard(card, btn.getAttribute("aria-expanded") !== "true");
  });

  function setAllOpen(listEl, open) {
    listEl.querySelectorAll(".plugin-card").forEach(function (c) { setOpen(c, open); });
  }
  var expandAllBtn = document.getElementById("expand-all");
  var collapseAllBtn = document.getElementById("collapse-all");
  if (expandAllBtn) expandAllBtn.addEventListener("click", function () { setAllOpen(document.getElementById("plugin-list"), true); });
  if (collapseAllBtn) collapseAllBtn.addEventListener("click", function () { setAllOpen(document.getElementById("plugin-list"), false); });

  /* ---------- search / filter / sort ---------- */
  var state = { filter: "all", query: "", sort: "newest" };
  var listEl = document.getElementById("plugin-list");
  var emptyEl = document.getElementById("empty-state");
  var countLine = document.getElementById("result-count");
  var searchInput = document.getElementById("search-input");
  var sortSelect = document.getElementById("sort-select");

  function haystack(p) {
    var parts = [p.name, p.tagline, p.blurb, p.kind, p.kindBadge, p.release, p.releaseName];
    (p.chips || []).forEach(function (c) { parts.push(c); });
    (p.highlights || []).forEach(function (h) { parts.push(h); });
    p.sections.forEach(function (s) {
      parts.push(s.title);
      s.rows.forEach(function (r) { parts.push(r[0]); parts.push(r[2]); });
    });
    return parts.join(" ").toLowerCase();
  }
  released.forEach(function (p) { p._hay = haystack(p); });

  function matches(p) {
    if (state.filter === "Synth" && p.kind !== "Synth") return false;
    if (state.filter === "Effect" && p.kind !== "Effect") return false;
    if (state.filter === "manual" && !p.manual) return false;
    if (state.query) {
      var terms = state.query.toLowerCase().split(/\s+/).filter(Boolean);
      for (var i = 0; i < terms.length; i++) {
        if (p._hay.indexOf(terms[i]) === -1) return false;
      }
    }
    return true;
  }
  function sorted(list) {
    var arr = list.slice();
    if (state.sort === "az") arr.sort(function (a, b) { return a.name.localeCompare(b.name); });
    else if (state.sort === "oldest") arr.sort(function (a, b) { return String(a.published || "").localeCompare(String(b.published || "")); });
    else if (state.sort === "downloads") arr.sort(function (a, b) {
      return ((b.download ? b.download.downloads : 0) - (a.download ? a.download.downloads : 0)) ||
             String(b.published || "").localeCompare(String(a.published || ""));
    });
    else arr.sort(function (a, b) { return String(b.published || "").localeCompare(String(a.published || "")); });
    return arr;
  }

  function render() {
    var visible = sorted(released.filter(matches));
    listEl.innerHTML = visible.map(cardHtml).join("");
    emptyEl.hidden = visible.length !== 0;
    countLine.textContent = visible.length === released.length
      ? "Showing all " + released.length + " released plugins."
      : "Showing " + visible.length + " of " + released.length + " released plugins.";
    // Re-open deep-linked / previously opened card present in the new DOM.
    var hash = (location.hash || "").replace(/^#/, "");
    if (hash) {
      var card = document.getElementById(hash);
      if (card && listEl.contains(card)) setOpen(card, true);
    }
  }

  document.getElementById("filter-chips").addEventListener("click", function (ev) {
    var btn = ev.target.closest ? ev.target.closest(".chip-btn") : null;
    if (!btn) return;
    document.querySelectorAll(".chip-btn").forEach(function (b) { b.classList.toggle("active", b === btn); });
    state.filter = btn.dataset.filter;
    render();
  });
  var searchTimer = null;
  searchInput.addEventListener("input", function () {
    clearTimeout(searchTimer);
    searchTimer = setTimeout(function () { state.query = searchInput.value.trim(); render(); }, 120);
  });
  sortSelect.addEventListener("change", function () { state.sort = sortSelect.value; render(); });
  var resetBtn = document.getElementById("reset-search");
  if (resetBtn) resetBtn.addEventListener("click", function () {
    state.filter = "all"; state.query = ""; searchInput.value = "";
    document.querySelectorAll(".chip-btn").forEach(function (b) { b.classList.toggle("active", b.dataset.filter === "all"); });
    render();
  });

  /* ---------- install: copy path ---------- */
  var copyBtn = document.getElementById("copy-path");
  if (copyBtn) copyBtn.addEventListener("click", function () {
    var path = document.getElementById("vst3-path").textContent.trim();
    var feedback = document.getElementById("copy-feedback");
    function done(ok) { feedback.textContent = ok ? "Copied ✓" : "Copy failed — select the path and press Ctrl+C."; }
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(path).then(function () { done(true); }, function () { done(false); });
    } else { done(false); }
  });

  /* ---------- deep link on load / hash change ---------- */
  function openFromHash() {
    var id = (location.hash || "").replace(/^#/, "");
    if (!id) return;
    var card = document.getElementById(id);
    if (card) setOpen(card, true);
  }
  window.addEventListener("hashchange", openFromHash);

  document.getElementById("year").textContent = String(new Date().getFullYear());

  render();
  openFromHash();
})();
