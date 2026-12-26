# AquaSlopper website

Static landing page for the released plugins in this repo. No build step, no
framework, no dependencies — plain HTML/CSS/JS so it works anywhere static
files are served (and in the Arena preview).

## Run / preview locally

```bash
# from the repo root
python3 -m http.server 8000 --bind 0.0.0.0 --directory website
# then open http://localhost:8000 in your browser (locally)
```

## Publish (GitHub Pages)

1. Merge the website branch to `main`.
2. In the GitHub repo: **Settings → Pages → Build and deployment → Source:
   “GitHub Actions”** (one-time).
3. `.github/workflows/pages.yml` deploys `website/` on pushes to `main` that
   touch `website/`, and on demand (Actions → “Deploy website to GitHub
   Pages” → Run workflow).

## How updating works (automatic)

The catalogue on the page — tag, date, download/manual URLs, file sizes,
download counts, hero “latest” panel, catalogue statistics — is **generated
from the live GitHub releases** by `website/tools/sync_releases.py`. The
workflow `.github/workflows/update-website.yml` runs it:

- **automatically when a release is published** (`release: published`),
- when `website/catalogue.json` or the sync script changes on `main`,
- manually via *Actions → “Sync website catalogue from releases” → Run workflow*.

If the regenerated `website/assets/js/plugins-data.js` differs, the workflow
commits it to `main` and dispatches the Pages deploy. **Release facts are
never hand-edited** — publish the GitHub release and the website follows.

### What is automatic vs. curated

| Automatic (from the release) | Curated (`website/catalogue.json`) |
|---|---|
| Plugin appears/disappears, release tag & date, newest-first order | Name, tagline, blurb |
| `.7z` download button (URL, size, live download count) | Highlights & spec chips |
| PDF manual button **iff** the release ships a PDF asset | The deep parameter-guide tables |
| Screenshot = first image in the release body (or local override) | Screenshot override (`image`/`imageLabel`) |
| Hero “Latest” panel + catalogue stats | Source link/label |

A **new plug-in with no catalogue entry yet** gets a complete stub card the
moment its release publishes: download, manual (when shipped), screenshot
from the release body (first download asset only), facts, plus highlights
harvested from the release-body bullets. Its parameter guide shows
“in preparation” until you add the deep entry — then the next sync fills it
in. Plug-ins under `plugins/` with **no release yet are not listed at all** —
the site shows shipped releases only. The day such a project publishes a
release, it appears automatically as a normal released card.

### Adding the deep entry for a new plug-in

1. In `website/catalogue.json`, add an entry (clone a neighbour):
   `id` (slug), name/tagline/kind, `assetMatch` = the exact
   `.7z` filename from the release, `manualMatch` = the exact manual PDF
   filename when there is one, blurb/highlights/chips, and the `sections`
   tables from the plug-in source (`AudioParameter…` constructions — keep the
   Range/default column accurate; for Ridge 6 the reference is
   `design/R6-Synth.md`).
2. Screenshot: leave `image` absent to inherit the release-body screenshot,
   or set `image` + `imageLabel` to a self-hosted file under
   `website/assets/img/shots/`.
3. Push to `main` (syncs automatically), or run the sync workflow manually:
   `python3 website/tools/sync_releases.py`.
4. Sanity-check any time:
   ```bash
   node --check website/assets/js/app.js
   python3 website/check_catalogue.py   # validates plugins-data.js vs. live releases
   ```

## Layout

| File | Purpose |
|---|---|
| `index.html` | Page structure: hero (latest release), catalogue toolbar, install section, footer |
| `website/catalogue.json` | **Hand-curated deep content** (blurb, highlights, parameter tables, asset/manual filename matching) — the only catalogue file you edit by hand |
| `website/assets/js/plugins-data.js` | **Generated** by the sync script (release facts + curated content). Do not hand-edit facts here |
| `website/tools/sync_releases.py` | The automation (stdlib only): GitHub API → merge → validate → `plugins-data.js`; also generates fallback panel artwork into `assets/img/art/` when needed |
| `website/check_catalogue.py` | Independent validator: checks the generated catalogue against the live releases page |
| `assets/js/app.js` | Renders the catalogue; search (incl. parameter rows), Synth/Effect/manual filters, sorting, expandable guides, `#plugin-id` deep links, screenshot fallbacks |
| `assets/css/style.css` | Hardware-panel theme (charcoal/ivory/amber `#D9953B`/LED red `#E44C35`, matching `shared/source/HardwareLookAndFeel`) |
| `assets/img/logo.png` | Copied from `shared/assets/AquaSlopperLogo.png` |
| `assets/img/r6-banner.png` | Copied from `design/R6.png` (Ridge 6 artwork; social-preview image) |
| `assets/img/shots/*.png` | Self-hosted editor screenshots supplied for the grouped v1/v4 releases (DeepVerb, StepGate, StringEnsemble, 4delayer) |
| `assets/img/art/<plugin>.svg` | Panel artwork fallbacks (used if a screenshot ever fails to load, and for auto-discovered plug-ins without a body screenshot) |
| `assets/fonts/` | Satoshi Regular/Medium/Bold, copied from `shared/assets/` |

Editor screenshots otherwise hot-link from the GitHub release bodies
(`github.com/user-attachments/assets/…`) — the same images shown on the
releases page — so they stay in sync without bloating this repo.

## Data provenance

Parameter rows were extracted from each plug-in's source in this repo
(`archive/<Plugin>/source/PluginProcessor.cpp`). StringEnsemble's source is
not in this checkout's `archive/`; its table comes from PR #43
(“Add StringEnsemble VST3 synth and opt-in vertical faders”), linked in its
card. Unreleased projects are intentionally absent from the site.

