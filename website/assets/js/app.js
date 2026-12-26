/* AquaSlopper website — catalogue renderer.
   Data: window.AQUASLOPPER_DATA (assets/js/plugins-data.js).
   Each entry shows the interface screenshot, a short description, the
   release/download information and — collapsed by default — the parameter
   reference. Search covers names, descriptions and parameter rows. */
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
    return (p.sections || []).reduce(function (a, s) { return a + s.rows.length; }, 0);
  }

  var released = DATA.plugins.filter(function (p) { return p.released !== false; });

  /* ---------- catalogue count + latest release line ---------- */
  var countEl = document.getElementById("catalogue-count");
  if (countEl) {
    countEl.textContent = released.length + " released plug-ins";
  }
  var latestEl = document.getElementById("latest-line");
  if (latestEl && released.length) {
    var latest = released.slice().sort(function (a, b) {
      return String(b.published || "").localeCompare(String(a.published || ""));
    })[0];
    latestEl.innerHTML =
      'Latest release: <a href="#' + esc(latest.id) + '">' + esc(latest.name) + " " +
      esc(latest.release) + "</a> · " + esc(fmtDate(latest.published));
  }

  /* ---------- screenshot fallback (capture phase: error events don't bubble) ---------- */
  window.addEventListener("error", function (ev) {
    var t = ev.target;
    if (t && t.tagName === "IMG" && t.dataset && t.dataset.fallback) {
      t.src = t.dataset.fallback;
      delete t.dataset.fallback;
    }
  }, true);

  /* ---------- entry rendering ---------- */
  function sectionsHtml(p) {
    return (p.sections || []).map(function (s) {
      var rows = s.rows.map(function (r) {
        return "<tr><td class=\"ctl\">" + esc(r[0]) + '</td><td class="rng">' + esc(r[1]) +
               "</td><td>" + esc(r[2]) + "</td></tr>";
      }).join("");
      return "<h4>" + esc(s.title) + "</h4>" +
        (s.note ? '<p class="param-note">' + esc(s.note) + "</p>" : "") +
        '<div class="table-wrap"><table class="params"><thead><tr><th>Control</th><th>Range / default</th><th>Description</th></tr></thead>' +
        "<tbody>" + rows + "</tbody></table></div>";
    }).join("");
  }

  function cardHtml(p) {
    var metaParts = ["<b>" + esc(p.release) + "</b> · " + esc(fmtDate(p.published))];
    if (p.download) metaParts.push(esc(p.download.file) + " · " + esc(p.download.sizeMB));

    var actions = "";
    if (p.download) {
      actions += '<a class="btn btn-primary" href="' + esc(p.download.url) + '">Download' +
        ' <span class="btn-size">.7z · ' + esc(p.download.sizeMB) + "</span></a>";
    } else {
      actions += '<span class="no-download">No download available yet.</span>';
    }
    if (p.manual) {
      actions += '<a class="manual-link" href="' + esc(p.manual.url) + '">Manual (PDF)</a>';
    }

    var rows = paramRows(p);
    var reference = "";
    if (rows > 0) {
      reference =
        '<button type="button" class="details-toggle" aria-expanded="false" aria-controls="details-' + esc(p.id) + '">' +
          '<span class="details-label">Parameter reference</span>' +
          '<span class="count">' + rows + " parameters</span>" +
          '<span class="chev" aria-hidden="true">⌄</span>' +
        "</button>" +
        '<div class="details-region" id="details-' + esc(p.id) + '" aria-hidden="true">' +
          '<div class="details-inner"><div class="details-content">' +
            sectionsHtml(p) +
          "</div></div>" +
        "</div>";
    }

    return (
      '<article class="plugin-card" id="' + esc(p.id) + '" data-kind="' + esc(p.kind) + '" data-manual="' + (p.manual ? "1" : "0") + '">' +
        '<div class="card-main">' +
          '<div class="card-media">' +
            '<img src="' + esc(p.image) + '" alt="' + esc(p.name) + ' plug-in interface' +
              '" loading="lazy" data-fallback="' + esc(p.imageFallback) + '">' +
          "</div>" +
          '<div class="card-body">' +
            '<div class="title-row"><h3>' + esc(p.name) + "</h3>" +
              '<span class="plugin-kind">' + esc(p.kindBadge) + "</span></div>" +
            '<p class="blurb">' + esc(p.blurb) + "</p>" +
            '<p class="meta-line">' + metaParts.join(" · ") + "</p>" +
            '<div class="actions">' + actions + "</div>" +
          "</div>" +
        "</div>" +
        reference +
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

  /* ---------- search / filter ---------- */
  var state = { filter: "all", query: "" };
  var listEl = document.getElementById("plugin-list");
  var emptyEl = document.getElementById("empty-state");
  var countLine = document.getElementById("result-count");
  var searchInput = document.getElementById("search-input");

  function haystack(p) {
    var parts = [p.name, p.tagline, p.blurb, p.kind, p.kindBadge, p.release, p.releaseName];
    (p.chips || []).forEach(function (c) { parts.push(c); });
    (p.highlights || []).forEach(function (h) { parts.push(h); });
    (p.sections || []).forEach(function (s) {
      parts.push(s.title);
      s.rows.forEach(function (r) { parts.push(r[0]); parts.push(r[2]); });
    });
    return parts.join(" ").toLowerCase();
  }
  released.forEach(function (p) { p._hay = haystack(p); });

  function matches(p) {
    if (state.filter === "Synth" && p.kind !== "Synth") return false;
    if (state.filter === "Effect" && p.kind !== "Effect") return false;
    if (state.query) {
      var terms = state.query.toLowerCase().split(/\s+/).filter(Boolean);
      for (var i = 0; i < terms.length; i++) {
        if (p._hay.indexOf(terms[i]) === -1) return false;
      }
    }
    return true;
  }

  function render() {
    var visible = released.filter(matches);
    listEl.innerHTML = visible.map(cardHtml).join("");
    emptyEl.hidden = visible.length !== 0;
    countLine.textContent = visible.length === released.length
      ? ""
      : "Showing " + visible.length + " of " + released.length + " plug-ins";
    var hash = (location.hash || "").replace(/^#/, "");
    if (hash) {
      var card = document.getElementById(hash);
      if (card && listEl.contains(card)) setOpen(card, true);
    }
  }

  var chipsEl = document.getElementById("filter-chips");
  if (chipsEl) chipsEl.addEventListener("click", function (ev) {
    var btn = ev.target.closest ? ev.target.closest(".chip-btn") : null;
    if (!btn) return;
    document.querySelectorAll(".chip-btn").forEach(function (b) {
      var active = b === btn;
      b.classList.toggle("active", active);
      b.setAttribute("aria-pressed", active ? "true" : "false");
    });
    state.filter = btn.dataset.filter;
    render();
  });

  if (searchInput) {
    var searchTimer = null;
    searchInput.addEventListener("input", function () {
      clearTimeout(searchTimer);
      searchTimer = setTimeout(function () { state.query = searchInput.value.trim(); render(); }, 120);
    });
  }

  var resetBtn = document.getElementById("reset-search");
  if (resetBtn) resetBtn.addEventListener("click", function () {
    state.filter = "all"; state.query = "";
    if (searchInput) searchInput.value = "";
    document.querySelectorAll(".chip-btn").forEach(function (b) {
      var active = b.dataset.filter === "all";
      b.classList.toggle("active", active);
      b.setAttribute("aria-pressed", active ? "true" : "false");
    });
    render();
  });

  /* ---------- installation: copy path ---------- */
  var copyBtn = document.getElementById("copy-path");
  if (copyBtn) copyBtn.addEventListener("click", function () {
    var path = document.getElementById("vst3-path").textContent.trim();
    var feedback = document.getElementById("copy-feedback");
    function done(ok) { feedback.textContent = ok ? "Copied." : "Copy failed — select the path and press Ctrl+C."; }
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

  var yearEl = document.getElementById("year");
  if (yearEl) yearEl.textContent = String(new Date().getFullYear());

  render();
  openFromHash();
})();
