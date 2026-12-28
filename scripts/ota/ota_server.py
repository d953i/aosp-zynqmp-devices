#!/usr/bin/env python3
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
"""OTA server for the AMD ZynqMP boards: hands out what a17_8_ota.sh published, nothing else.

  <root>/<product>/<pl>/latest.json    the newest package (ota_publish.py)
  <root>/<product>/<pl>/<name>.zip     the package; update_engine streams payload.bin out of it with byte ranges

<pl> is the PL design in the boot firmware ("none" without one), so a board only finds images made for its bitstream.
Read only: GET and HEAD of .json and .zip files below <root>. Python standard library only.
Usage: ota_server.py [--root DIR] [--port 8090] [--bind ADDRESS]
"""
import argparse
import http.server
import os
import re
import sys
import urllib.parse

NAME = re.compile(r"[A-Za-z0-9_][A-Za-z0-9._-]*\Z")
TYPES = {".json": "application/json", ".zip": "application/zip"}
CHUNK = 1 << 20


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "ota"
    sys_version = ""
    timeout = 60
    root = "."

    def do_GET(self):
        self.answer(True)

    def do_HEAD(self):
        self.answer(False)

    def find(self):
        """The file for the request's path, or None. Every part must be a plain name: no "..", no hidden files."""
        parts = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path).split("/")[1:]
        if len(parts) != 3 or not all(NAME.match(p) for p in parts):
            return None
        if os.path.splitext(parts[2])[1] not in TYPES:
            return None
        path = os.path.realpath(os.path.join(self.root, *parts))
        if not path.startswith(self.root + os.sep) or not os.path.isfile(path):
            return None
        return path

    def byte_range(self, size):
        """(first, last, partial) of the Range header; ValueError if it asks for nothing that exists."""
        m = re.fullmatch(r"bytes=(\d*)-(\d*)", self.headers.get("Range", "").strip())
        if not m or m.groups() == ("", ""):
            return 0, size - 1, False       # no range, or a form we need not support (several ranges): the whole file
        first, last = m.groups()
        if first == "":                     # the last n bytes
            if int(last) == 0 or size == 0:
                raise ValueError
            return max(0, size - int(last)), size - 1, True
        first = int(first)
        last = min(int(last), size - 1) if last else size - 1
        if first >= size or last < first:
            raise ValueError
        return first, last, True

    def empty(self, code, **headers):
        self.send_response(code)
        for k, v in headers.items():
            self.send_header(k.replace("_", "-"), v)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def answer(self, body):
        path = self.find()
        if path is None:
            return self.empty(404)
        with open(path, "rb") as f:
            size = os.fstat(f.fileno()).st_size
            try:
                first, last, partial = self.byte_range(size)
            except ValueError:
                return self.empty(416, Content_Range=f"bytes */{size}")
            left = last - first + 1
            self.send_response(206 if partial else 200)
            self.send_header("Content-Type", TYPES[os.path.splitext(path)[1]])
            self.send_header("Content-Length", str(left))
            self.send_header("Accept-Ranges", "bytes")
            if partial:
                self.send_header("Content-Range", f"bytes {first}-{last}/{size}")
            if path.endswith(".json"):
                self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            if not body:
                return
            f.seek(first)
            while left > 0:
                data = f.read(min(CHUNK, left))
                if not data:                # file got shorter: the client must see a broken transfer, not a short file
                    self.close_connection = True
                    return
                self.wfile.write(data)
                left -= len(data)

    def log_message(self, fmt, *args):
        r = self.headers.get("Range", "") if getattr(self, "headers", None) else ""
        print(self.address_string(), fmt % args, r, flush=True)

    def handle(self):
        try:
            super().handle()
        except (ConnectionError, TimeoutError):
            pass                            # the board stopped or restarted in the middle


def make_server(root, port, bind=""):
    handler = type("Handler", (Handler,), {"root": os.path.realpath(root)})
    return http.server.ThreadingHTTPServer((bind, port), handler)


def main():
    p = argparse.ArgumentParser(description="OTA server")
    p.add_argument("--root", default=os.path.expanduser("~/ota_zynqmp"))
    p.add_argument("--port", type=int, default=8090)
    p.add_argument("--bind", default="")
    a = p.parse_args()
    if not os.path.isdir(a.root):
        sys.exit(f"no folder {a.root}")
    s = make_server(a.root, a.port, a.bind)
    print(f"serving {a.root} on port {a.port}", flush=True)
    try:
        s.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()