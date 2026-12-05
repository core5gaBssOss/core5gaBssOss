#!/usr/bin/env python3
"""Read-only HTTP server for a vcpkg `files` binary cache (ADR-0663).

vcpkg's `files` provider stores each package as <dir>/<sha[:2]>/<sha>.zip. Its `http` provider
reads a URL template, e.g. `http,http://HOST:PORT/{sha}.zip,read`. This serves GET/HEAD
/<sha>.zip from the files layout, so one machine's cache is readable by every runner and every
Docker lab build on the tailnet. Nothing can be written; any other path is 404.

Usage: vcpkg_cache_server.py --dir ~/.cache/5gc-ci/vcpkg-cache --bind 100.x.y.z --port 8088
"""

import argparse
import http.server
import os
import re
import shutil

SHA_PATH = re.compile(r"^/([0-9a-f]{64})\.zip$")


def make_handler(cache_dir):
    class Handler(http.server.BaseHTTPRequestHandler):
        server_version = "vcpkg-cache/1"

        def _resolve(self):
            m = SHA_PATH.match(self.path)
            if not m:
                return None
            sha = m.group(1)
            path = os.path.join(cache_dir, sha[:2], sha + ".zip")
            return path if os.path.isfile(path) else None

        def _head(self, path):
            if path is None:
                self.send_response(404)
                self.send_header("Content-Length", "0")
                self.end_headers()
                return False
            self.send_response(200)
            self.send_header("Content-Type", "application/zip")
            self.send_header("Content-Length", str(os.path.getsize(path)))
            self.end_headers()
            return True

        def do_HEAD(self):
            self._head(self._resolve())

        def do_GET(self):
            path = self._resolve()
            if self._head(path):
                with open(path, "rb") as f:
                    shutil.copyfileobj(f, self.wfile, 1 << 20)

    return Handler


class Server(http.server.ThreadingHTTPServer):
    # vcpkg asks for every package at once; the default listen backlog of 5 resets the rest
    # (curl error 56), which vcpkg reads as a miss.
    request_queue_size = 128
    daemon_threads = True


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--dir", required=True)
    ap.add_argument("--bind", required=True, help="address to listen on, e.g. the Tailscale IPv4")
    ap.add_argument("--port", type=int, default=8088)
    args = ap.parse_args()
    cache_dir = os.path.realpath(os.path.expanduser(args.dir))
    server = Server((args.bind, args.port), make_handler(cache_dir))
    print(f"serving {cache_dir} on http://{args.bind}:{args.port}/<sha>.zip", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
