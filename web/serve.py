#!/usr/bin/env python3
"""Local preview server for the visualizer.

Like `python3 -m http.server`, but every response says `Cache-Control: no-cache`, so the browser
checks each file again on every load (a cheap 304 when nothing changed). Plain http.server sends
no caching headers; browsers then reuse ES modules from an earlier build and the page runs old
code even after a rebuild.

    web/serve.py              serves web/dist on http://localhost:8000
    web/serve.py --port 8001

For the sources with live reload, use `npm run dev` in web/ (Vite) instead: the browser can't
run the TypeScript in web/src as served files.
"""

import argparse
import functools
import http.server
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent


class NoCacheHandler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {
        **http.server.SimpleHTTPRequestHandler.extensions_map,
        ".js": "text/javascript",
        ".mjs": "text/javascript",
        ".wasm": "application/wasm",
    }

    def end_headers(self):
        self.send_header("Cache-Control", "no-cache")
        super().end_headers()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--dir", default=str(ROOT / "dist"), help="folder to serve (default: web/dist)")
    parser.add_argument("--port", type=int, default=8000)
    args = parser.parse_args()

    folder = pathlib.Path(args.dir).resolve()
    if not (folder / "index.html").exists():
        sys.exit(f"{folder} has no index.html; run web/build.sh first.")

    handler = functools.partial(NoCacheHandler, directory=str(folder))
    try:
        server = http.server.ThreadingHTTPServer(("127.0.0.1", args.port), handler)
    except OSError as error:
        sys.exit(f"Port {args.port} is busy ({error.strerror}). Stop the other server, or use --port {args.port + 1}.")
    print(f"Serving {folder} on http://localhost:{args.port}  (Ctrl+C to stop)")
    with server:
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass


if __name__ == "__main__":
    main()
