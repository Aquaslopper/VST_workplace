#!/usr/bin/env python3
"""Local preview server with cache-busting headers (development only).

Plain `python3 -m http.server` lets browsers heuristically cache index.html
and the JS/CSS, so the Arena preview can keep showing an old version after
files change. This wrapper serves the same directory with
`Cache-Control: no-store`, so every reload in the preview is the current
site. Not used in production — GitHub Pages serves website/ as-is.

Usage (from repo root):  python3 website/serve_local.py [port]
"""
import functools
import http.server
import pathlib
import sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8000
DIRECTORY = str(pathlib.Path(__file__).resolve().parent)


class NoCacheHandler(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
        self.send_header("Pragma", "no-cache")
        super().end_headers()


if __name__ == "__main__":
    handler = functools.partial(NoCacheHandler, directory=DIRECTORY)
    server = http.server.ThreadingHTTPServer(("0.0.0.0", PORT), handler)
    print(f"AquaSlopper website (no-cache) on http://0.0.0.0:{PORT} serving {DIRECTORY}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
