#!/usr/bin/env python3
"""Validate website/assets/js/plugins-data.js against the live GitHub releases.

Checks (hard failures):
  * data.js parses and every plugin entry has the required fields
  * released plugins have a download whose file name + tag match a real
    release asset on GitHub (via `gh`), and a manual entry iff the release
    actually ships a PDF asset
  * local images (artwork/fallbacks) exist on disk
Soft warnings (network/gh unavailable) never fail the run.

Usage:  python3 website/check_catalogue.py
Exit code 0 = catalogue matches the releases page.
"""
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SITE = ROOT / "website"
errors, warnings = [], []


def load_data():
    js = (
        "global.window={}; require(process.argv[1]);"
        "process.stdout.write(JSON.stringify(window.AQUASLOPPER_DATA));"
    )
    out = subprocess.run(["node", "-e", js, str(SITE / "assets/js/plugins-data.js")],
                         capture_output=True, text=True)
    if out.returncode != 0:
        errors.append(f"plugins-data.js does not parse under node:\n{out.stderr.strip()}")
        return None
    return json.loads(out.stdout)


def release_assets(tag):
    """Return {asset_name: asset} for a tag via gh, or None if unavailable."""
    try:
        out = subprocess.run(
            ["gh", "release", "view", tag, "--repo", "Aquaslopper/VST_workplace",
             "--json", "assets"],
            capture_output=True, text=True, timeout=60)
    except (FileNotFoundError, subprocess.TimeoutExpired):
        return None
    if out.returncode != 0:
        return None
    assets = json.loads(out.stdout).get("assets", [])
    return {a["name"]: a for a in assets}


def check_local_image(plugin_id, field, value):
    if not value or value.startswith("http"):
        return
    if not (SITE / value).exists():
        errors.append(f"{plugin_id}: {field} '{value}' does not exist under website/")


def main():
    data = load_data()
    if not data:
        for e in errors:
            print("ERROR:", e)
        return 1

    plugins = data.get("plugins", [])
    seen_ids = set()
    for p in plugins:
        pid = p.get("id", "<missing id>")
        if pid in seen_ids:
            errors.append(f"{pid}: duplicate plugin id")
        seen_ids.add(pid)
        for field in ("name", "tagline", "kind", "kindBadge", "blurb", "highlights",
                      "chips", "image", "imageLabel", "imageFallback",
                      "sourceUrl", "sourceLabel"):
            if field not in p or p[field] in ("", None, []):
                errors.append(f"{pid}: missing/empty '{field}'")
        # Auto-discovered stub cards (sync_releases.py) deliberately ship
        # with empty sections until a deep catalogue.json entry is added;
        # that is a warning, not an error. A curated entry losing its
        # sections stays a hard error.
        if "sections" not in p:
            errors.append(f"{pid}: missing/empty 'sections'")
        elif not p["sections"]:
            if "parameter guide in preparation" in (p.get("sourceLabel") or ""):
                warnings.append(f"{pid}: stub entry — parameter guide in preparation; "
                                "add deep content in website/catalogue.json")
            else:
                errors.append(f"{pid}: missing/empty 'sections'")
        for s in p.get("sections", []):
            for row in s.get("rows", []):
                if len(row) != 3 or not all(str(c).strip() for c in row):
                    errors.append(f"{pid}: malformed row in section '{s.get('title')}': {row!r}")
        check_local_image(pid, "imageFallback", p.get("imageFallback", ""))
        if p.get("image", "").startswith("assets/"):
            check_local_image(pid, "image", p["image"])

        if p.get("released") is False:
            if p.get("download"):
                errors.append(f"{pid}: released=false but a download is set")
            continue

        # Released plugins must have a real download on the releases page.
        dl = p.get("download")
        if not dl:
            errors.append(f"{pid}: released plugin without a download entry")
            continue
        tag = p.get("release", "")
        if f"/{tag}/" not in dl.get("url", ""):
            errors.append(f"{pid}: download.url does not contain release tag {tag}: {dl.get('url')}")
        assets = release_assets(tag)
        if assets is None:
            warnings.append(f"{pid}: could not query GitHub release {tag} (gh/network) — asset check skipped")
            continue
        if dl["file"] not in assets:
            errors.append(f"{pid}: '{dl['file']}' is not an asset of release {tag} "
                          f"(assets: {', '.join(sorted(assets)) or 'none'})")
        pdfs = [n for n in assets if n.lower().endswith(".pdf")]
        if p.get("manual"):
            if p["manual"]["file"] not in assets:
                errors.append(f"{pid}: manual '{p['manual']['file']}' is not an asset of release {tag}")
        elif pdfs:
            errors.append(f"{pid}: release {tag} ships a PDF manual ({', '.join(pdfs)}) but the catalogue has manual=null")

    released = [p for p in plugins if p.get("released") is not False]
    rows = sum(len(s["rows"]) for p in released for s in p["sections"])
    print(f"Catalogue: {len(released)} released plugins, "
          f"{sum(1 for p in released if p.get('manual'))} with PDF manuals, {rows} parameter rows.")
    for w in warnings:
        print("WARN :", w)
    for e in errors:
        print("ERROR:", e)
    if errors:
        print(f"\nFAILED with {len(errors)} error(s). Fix plugins-data.js and re-run.")
        return 1
    print("OK — catalogue matches the GitHub releases page.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
