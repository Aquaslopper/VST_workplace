#!/usr/bin/env python3
"""Auto-sync the website catalogue with the GitHub releases page.

Run by .github/workflows/pages.yml at deploy time (so the deployed page
always matches the live releases; no CI commit to main is needed — the
main branch ruleset rejects bot pushes, see update-website.yml), and by
.github/workflows/update-website.yml whenever a release is published
(validation there, then it dispatches the Pages deploy).

How it works
------------
* Release facts are NEVER hand-edited: tag, publish date, release name, the
  .7z download asset (URL/size/download count), the PDF manual asset and the
  first screenshot in the release body are all read live from the GitHub API
  (stdlib urllib only; GITHUB_TOKEN is used when present).
* Deep content (blurb, highlights, parameter tables) comes from
  website/catalogue.json, matched to a release asset via `assetMatch`
  (the exact .7z filename) or, failing that, by slugified plugin id.
* A brand-new plugin with no catalogue entry gets a complete stub card
  automatically — download, manual, screenshot, facts — with highlights
  harvested from the release-body bullets and an empty parameter guide that
  the site renders as "in preparation". Enrich it later in catalogue.json;
  the next sync picks the deep tables up without touching anything else.
* Unreleased plugins/ projects are deliberately NOT listed on the site at
  all -- the page shows shipped releases only. When such a project ships a
  release asset, it appears automatically as a normal released card.

Usage:
    python3 website/tools/sync_releases.py            # fetch + rewrite plugins-data.js
    python3 website/tools/sync_releases.py --dry-run  # print generated JS, write nothing
    python3 website/tools/sync_releases.py --fixture releases.json  # offline test mode

Exit codes: 0 ok (prints changed=true/false, also appended to $GITHUB_OUTPUT),
            1 validation failed (nothing written), 2 API/network failure.
"""
import argparse
import json
import math
import os
import pathlib
import re
import sys
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
WEBSITE = ROOT / "website"
DATA_JS = WEBSITE / "assets" / "js" / "plugins-data.js"
CATALOGUE_JSON = WEBSITE / "catalogue.json"
ART_DIR = WEBSITE / "assets" / "img" / "art"

HEADER = """/*
 * GENERATED FILE — do not hand-edit release facts in here.
 * Built by website/tools/sync_releases.py from website/catalogue.json
 * (deep content) merged with the live GitHub releases (tag/date/download/
 * manual). Edit catalogue.json for wording/parameter tables; publish a
 * GitHub release and the deployed copy is regenerated at Pages deploy
 * time (this committed copy is the local-preview snapshot; refresh it by
 * running the sync script locally — see website/README.md).
 */
"""


# --------------------------------------------------------------------------- #
# helpers
# --------------------------------------------------------------------------- #
def slugify(text):
    s = re.sub(r"[^a-z0-9]+", "-", str(text).lower()).strip("-")
    return re.sub(r"-+", "-", s)


def asset_base(filename):
    """'R6-Synth.vst3.7z' -> 'R6-Synth'; 'XenoKoi.Effect.vst3.7z' -> 'XenoKoi.Effect'."""
    name = filename
    for suf in (".7z", ".zip", ".tar.gz", ".tgz"):
        if name.lower().endswith(suf):
            name = name[: -len(suf)]
            break
    if name.lower().endswith(".vst3"):
        name = name[: -len(".vst3")]
    return name


def size_mb(nbytes):
    return f"{nbytes / 1_000_000:.1f} MB"


def prettify(name):
    words = re.findall(r"[A-Z]+(?![a-z])|[A-Z][a-z0-9]*|[a-z]+|[0-9]+", name.replace("_", " ").replace("-", " "))
    out = []
    for w in words:
        out.append(w.upper() if len(w) == 2 and w.isalpha() else w[:1].upper() + w[1:])
    return " ".join(out) or name


def strip_md(text):
    text = re.sub(r"<!--.*?-->", "", text or "", flags=re.S)
    text = re.sub(r"!\[[^\]]*\]\([^)]*\)", " ", text)
    text = re.sub(r"<img[^>]*>", " ", text)
    text = re.sub(r"<[^>]+>", " ", text)
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text)
    text = re.sub(r"[#>*`_~]", " ", text)
    return re.sub(r"\s+", " ", text).strip()


def body_highlights(body, limit=8):
    out = []
    for line in (body or "").splitlines():
        line = line.strip()
        m = re.match(r"^[-*•]\s+(.*)$", line)
        if m:
            txt = strip_md(m.group(1))
            if len(txt) >= 12:
                out.append(txt)
    return out[:limit]


def body_first_paragraph(body, limit=340):
    for para in re.split(r"\n\s*\n", body or ""):
        txt = strip_md(para)
        if len(txt) >= 40:
            return txt[:limit].rstrip() + ("…" if len(txt) > limit else "")
    return ""


def body_first_image(body):
    m = re.search(r"!\[[^\]]*\]\((https?://[^)\s]+)\)", body or "")
    if m:
        return m.group(1)
    m = re.search(r'<img[^>]+src="(https?://[^"]+)"', body or "", flags=re.I)
    return m.group(1) if m else None


# --------------------------------------------------------------------------- #
# panel artwork (generated only for plugins that have no screenshot/art yet)
# --------------------------------------------------------------------------- #
def ensure_artwork(plugin_id, name, tagline, kind):
    ART_DIR.mkdir(parents=True, exist_ok=True)
    path = ART_DIR / f"{plugin_id}.svg"
    rel = f"assets/img/art/{plugin_id}.svg"
    if path.exists():
        return rel
    accent = "#D9953B"
    motif = ""
    low = (name + " " + tagline).lower()
    if "gate" in low or "step" in low:
        for i in range(16):
            x = 110 + i * 62
            capy = 330 + (i * 37) % 230
            motif += (f'<rect x="{x}" y="310" width="10" height="300" rx="5" fill="#0f0e0c"/>'
                      f'<rect x="{x-14}" y="{capy}" width="38" height="22" rx="5" fill="#d8d2bf"/>'
                      f'<rect x="{x-14}" y="{capy+9}" width="38" height="4" fill="#E44C35"/>'
                      f'<circle cx="{x+5}" cy="660" r="10" fill="#333128" stroke="#55534a" stroke-width="2"/>')
    elif "reverb" in low or "verb" in low:
        for i, r in enumerate([70, 120, 175, 235, 300]):
            motif += f'<circle cx="600" cy="560" r="{r}" fill="none" stroke="{accent}" stroke-width="6" opacity="{0.95 - i * 0.16:.2f}"/>'
        motif += f'<circle cx="600" cy="560" r="16" fill="{accent}"/>'
    elif "delay" in low:
        for t in range(4):
            x = 150 + t * 250
            for dd in range(5):
                motif += (f'<circle cx="{x + dd * 38}" cy="{430 + dd * 34}" r="{26 - dd * 3}" fill="none" '
                          f'stroke="#5B8DEF" stroke-width="5" opacity="{1 - dd * 0.18:.2f}"/>')
            motif += f'<text x="{x}" y="640" fill="#cfc8b2" font-size="30" font-weight="700">TAP {t+1}</text>'
    else:
        n = 7
        for i in range(n):
            cx = 150 + i * 150
            ang = math.radians(-135 + i * (270 / (n - 1)))
            x2 = cx + 32 * math.sin(ang)
            y2 = 520 - 32 * math.cos(ang)
            motif += (f'<circle cx="{cx}" cy="520" r="44" fill="#23221e" stroke="#55534a" stroke-width="3"/>'
                      f'<line x1="{cx}" y1="520" x2="{x2:.0f}" y2="{y2:.0f}" stroke="{accent}" stroke-width="6" stroke-linecap="round"/>')
    screws = ""
    for x, y in [(36, 36), (1164, 36), (36, 764), (1164, 764)]:
        screws += (f'<circle cx="{x}" cy="{y}" r="13" fill="#2b2a26" stroke="#4a4840" stroke-width="2"/>'
                   f'<line x1="{x-8}" y1="{y}" x2="{x+8}" y2="{y}" stroke="#6b675c" stroke-width="3"/>')
    svg = f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1200 800" role="img" aria-label="{name} panel artwork">
<defs><linearGradient id="bg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#26241f"/><stop offset="0.5" stop-color="#1b1a16"/><stop offset="1" stop-color="#141311"/></linearGradient></defs>
<rect width="1200" height="800" fill="url(#bg)"/>
<rect y="0" width="1200" height="10" fill="{accent}"/>
<rect x="0" y="150" width="1200" height="2" fill="#3a382f"/><rect x="0" y="153" width="1200" height="2" fill="#0c0b09"/>
<text x="70" y="112" font-family="Satoshi, Arial, sans-serif" font-size="74" font-weight="700" fill="#EDE6D6" letter-spacing="2">{name.upper()}</text>
<text x="72" y="248" font-family="Satoshi, Arial, sans-serif" font-size="34" font-weight="500" fill="#A79F8D" letter-spacing="6">{tagline.upper()}</text>
<rect x="70" y="272" width="180" height="8" fill="{accent}"/>
{motif}
{screws}
<text x="1130" y="748" text-anchor="end" font-family="Satoshi, Arial, sans-serif" font-size="26" font-weight="700" fill="#6f6a5c" letter-spacing="3">AQUASLOPPER</text>
</svg>
'''
    path.write_text(svg)
    return rel


# --------------------------------------------------------------------------- #
# GitHub API
# --------------------------------------------------------------------------- #
def fetch_releases(repo):
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "aquaslopper-website-sync"}
    if token:
        headers["Authorization"] = f"Bearer {token}"
    releases, page = [], 1
    while page <= 10:
        url = f"https://api.github.com/repos/{repo}/releases?per_page=100&page={page}"
        req = urllib.request.Request(url, headers=headers)
        try:
            with urllib.request.urlopen(req, timeout=30) as resp:
                batch = json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as e:
            print(f"GitHub API error {e.code} for {url}: {e.reason}", file=sys.stderr)
            sys.exit(2)
        except urllib.error.URLError as e:
            print(f"Network error reaching GitHub API: {e.reason}", file=sys.stderr)
            sys.exit(2)
        if not batch:
            break
        releases.extend(batch)
        if len(batch) < 100:
            break
        page += 1
    return [r for r in releases if r.get("published_at") and not r.get("draft") and not r.get("prerelease")]


# --------------------------------------------------------------------------- #
# merge
# --------------------------------------------------------------------------- #
def pick_manual(release_assets, download_assets, dl_asset, curated):
    pdfs = [a for a in release_assets if a["name"].lower().endswith(".pdf")]
    if not pdfs:
        return None
    want = curated.get("manualMatch") if curated else None
    if want:
        for a in pdfs:
            if a["name"] == want:
                return a
    if len(download_assets) == 1:
        return pdfs[0]
    stem = slugify(asset_base(dl_asset["name"])).replace("-", "")
    best, best_score = None, 0
    for a in pdfs:
        cand = slugify(asset_base(a["name"])).replace("-", "").replace("manual", "")
        score = len(set(stem) & set(cand))
        if stem and cand and (stem in cand or cand in stem):
            score += 10
        if score > best_score:
            best, best_score = a, score
    return best


def asset_entry(a):
    return {"file": a["name"], "url": a["browser_download_url"],
            "sizeMB": size_mb(a.get("size", 0)), "downloads": a.get("download_count", 0)}


def build(catalogue, releases, repo):
    curated_by_asset = {}
    curated_by_id = {}
    for e in catalogue.get("plugins", []):
        curated_by_id[e["id"]] = e
        if e.get("assetMatch"):
            curated_by_asset[e["assetMatch"]] = e

    releases_sorted = sorted(releases, key=lambda r: r.get("published_at") or "", reverse=True)
    plugins, used_ids = [], set()

    for rel in releases_sorted:
        assets = rel.get("assets", [])
        dl_assets = [a for a in assets if a["name"].lower().endswith((".7z", ".zip"))]
        if not dl_assets:
            continue
        body_image = body_first_image(rel.get("body") or "")
        for idx, dl in enumerate(dl_assets):
            base = asset_base(dl["name"])
            pid = slugify(base)
            cur = curated_by_asset.get(dl["name"]) or curated_by_id.get(pid)
            if cur:
                pid = cur["id"]
            if pid in used_ids:  # newest release wins
                continue
            used_ids.add(pid)
            tag = rel.get("tag_name", "")
            manual_asset = pick_manual(assets, dl_assets, dl, cur or {})

            if cur:
                entry = {k: cur[k] for k in ("id", "name", "tagline", "kind", "kindBadge",
                                              "blurb", "highlights", "chips", "sections",
                                              "sourceUrl", "sourceLabel") if k in cur}
                image = cur.get("image")
                image_label = cur.get("imageLabel")
                fallback = cur.get("imageFallback") or ensure_artwork(pid, entry["name"], entry.get("tagline", ""), entry.get("kind", ""))
            else:
                name = prettify(base)
                blurb = body_first_paragraph(rel.get("body") or "") or f"{name} — released in {tag}. See the release notes on GitHub."
                low = (rel.get("name", "") + " " + name + " " + (rel.get("body") or "")).lower()
                kind = "Synth" if any(w in low for w in ("synth", "synthesizer", "oscillator")) else "Effect"
                entry = {
                    "id": pid, "name": name,
                    "tagline": strip_md((rel.get("name") or name).splitlines()[0])[:80] or name,
                    "kind": kind,
                    "kindBadge": "Instrument" if kind == "Synth" else "Effect",
                    "blurb": blurb[:340],
                    "highlights": body_highlights(rel.get("body") or []),
                    "chips": [tag] + (["PDF manual"] if manual_asset else []),
                    "sections": [],
                    "sourceUrl": rel.get("html_url") or f"https://github.com/{repo}/releases/tag/{tag}",
                    "sourceLabel": f"Source: GitHub release {tag} (parameter guide in preparation)",
                }
                image = body_image if (idx == 0 and body_image) else None
                image_label = f"Editor screenshot — release {tag}" if image else "Panel artwork"
                fallback = ensure_artwork(pid, name, entry["tagline"], kind)
                if not image:
                    image = fallback

            if not image:  # curated entry without image: body image (first asset) or artwork
                image = body_image if idx == 0 else None
                image_label = f"Editor screenshot — release {tag}" if image else "Panel artwork"
                if not image:
                    image = ensure_artwork(pid, entry["name"], entry.get("tagline", ""), entry.get("kind", ""))
            if not image_label:
                image_label = "Editor screenshot" if image.startswith("assets/") is False else "Panel artwork"

            full = {
                "id": entry["id"], "name": entry["name"], "tagline": entry["tagline"],
                "kind": entry["kind"], "kindBadge": entry["kindBadge"],
                "release": tag, "published": (rel.get("published_at") or "")[:10] or None,
                "releaseName": rel.get("name") or tag,
                "download": asset_entry(dl),
                "manual": asset_entry(manual_asset) if manual_asset else None,
                "image": image, "imageLabel": image_label, "imageFallback": fallback,
                "blurb": entry["blurb"], "highlights": entry["highlights"],
                "chips": entry["chips"], "sections": entry["sections"],
                "sourceUrl": entry["sourceUrl"], "sourceLabel": entry["sourceLabel"],
            }
            plugins.append(full)

    # NOTE: unreleased plugins/ projects are deliberately NOT listed.
    # The site shows shipped releases only (see website/README.md).
    plugins.sort(key=lambda p: (p.get("published") or "", p["name"]), reverse=True)
    return plugins


def validate(plugins):
    errors, seen = [], set()
    for p in plugins:
        if p["id"] in seen:
            errors.append(f"duplicate id {p['id']}")
        seen.add(p["id"])
        for f in ("name", "tagline", "kind", "kindBadge", "blurb", "image", "imageLabel",
                  "imageFallback", "sourceUrl", "sourceLabel"):
            if not p.get(f):
                errors.append(f"{p['id']}: missing {f}")
        if p.get("released") is not False:
            if not p.get("download", {}).get("url"):
                errors.append(f"{p['id']}: released plugin without download url")
        for s in p.get("sections", []):
            for row in s.get("rows", []):
                if len(row) != 3:
                    errors.append(f"{p['id']}: malformed row {row!r}")
        for f in ("image", "imageFallback"):
            v = p.get(f, "")
            if v.startswith("assets/") and not (WEBSITE / v).exists():
                errors.append(f"{p['id']}: {f} '{v}' missing on disk")
    return errors


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", default="Aquaslopper/VST_workplace")
    ap.add_argument("--fixture", help="JSON file with a releases array (offline test mode)")
    ap.add_argument("--catalogue", default=str(CATALOGUE_JSON))
    ap.add_argument("--dry-run", action="store_true", help="print generated JS instead of writing")
    args = ap.parse_args()

    catalogue = json.loads(pathlib.Path(args.catalogue).read_text())
    if args.fixture:
        releases = json.loads(pathlib.Path(args.fixture).read_text())
        if isinstance(releases, dict):
            releases = releases.get("releases", [])
    else:
        releases = fetch_releases(args.repo)

    plugins = build(catalogue, releases, args.repo)
    errors = validate(plugins)
    if errors:
        for e in errors:
            print("ERROR:", e, file=sys.stderr)
        print("Validation failed — plugins-data.js NOT written.", file=sys.stderr)
        return 1

    data = {"repoUrl": f"https://github.com/{args.repo}",
            "releasesUrl": f"https://github.com/{args.repo}/releases",
            "platform": "Windows · VST3 · 64-bit (also runs in FL Studio)",
            "plugins": plugins}
    js = HEADER + "window.AQUASLOPPER_DATA = " + json.dumps(data, ensure_ascii=False, indent=2) + ";\n"

    released = [p for p in plugins if p.get("released") is not False]
    rows = sum(len(s["rows"]) for p in released for s in p["sections"])
    print(f"Catalogue: {len(released)} released plugins, "
          f"{sum(1 for p in released if p.get('manual'))} manuals, {rows} parameter rows.", file=sys.stderr)

    if args.dry_run:
        sys.stdout.write(js)
        return 0

    old = DATA_JS.read_text() if DATA_JS.exists() else ""
    changed = old != js
    if changed:
        DATA_JS.write_text(js)
    print("changed=" + ("true" if changed else "false"), file=sys.stderr)
    gh_out = os.environ.get("GITHUB_OUTPUT")
    if gh_out:
        with open(gh_out, "a") as fh:
            fh.write(f"changed={'true' if changed else 'false'}\n")
            fh.write(f"released_count={len(released)}\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
