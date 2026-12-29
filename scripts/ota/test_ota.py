#!/usr/bin/env python3
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
"""Tests of ota_publish.py, ota_server.py and ota_github.py with a small made-up package: python3 test_ota.py"""
import http.client
import json
import os
import tempfile
import threading
import unittest
import zipfile

import ota_github
import ota_publish
import ota_server

PAYLOAD = bytes(range(256)) * 5000


def write(path, text=""):
    with open(path, "w") as f:
        f.write(text)


def package(path, version="1", ts=1000, stored=True, kind="AB", size=None):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("META-INF/com/android/metadata",
                   f"ota-type={kind}\npost-build-incremental={version}\npost-timestamp={ts}\n")
        z.writestr("META-INF/com/android/otacert", "own certificate\n")
        z.writestr("payload.bin", PAYLOAD, zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED)
        z.writestr("payload_properties.txt", f"FILE_HASH=abc=\nFILE_SIZE={size or len(PAYLOAD)}\n")


class Ota(unittest.TestCase):
    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.addCleanup(self.t.cleanup)
        self.root = os.path.join(self.t.name, "root")
        os.mkdir(self.root)
        self.pkg = os.path.join(self.t.name, "in.zip")
        s = ota_server.make_server(self.root, 0, "127.0.0.1")
        s.RequestHandlerClass.log_message = lambda *a: None
        self.port = s.server_address[1]
        threading.Thread(target=s.serve_forever, daemon=True).start()
        self.addCleanup(s.server_close)
        self.addCleanup(s.shutdown)

    def pub(self, version="1", **kw):
        package(self.pkg, version, **kw)
        return ota_publish.publish(self.pkg, self.root, "board", "none", version)

    def get(self, path, method="GET", **headers):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=5)
        self.addCleanup(c.close)
        c.request(method, path, headers=headers)
        r = c.getresponse()
        return r, r.read()

    def test_stream_payload(self):
        self.pub()
        r, b = self.get("/board/none/latest.json")
        self.assertEqual(r.status, 200)
        m = json.loads(b)
        a, n = m["payload_offset"], m["payload_size"]
        r, b = self.get("/board/none/" + m["file"], Range=f"bytes={a}-{a + n - 1}")
        self.assertEqual((r.status, b), (206, PAYLOAD))
        self.assertEqual(r.getheader("Content-Range"), f"bytes {a}-{a + n - 1}/{m['file_size']}")
        r, b = self.get("/board/none/" + m["file"], Range=f"bytes={a + 1000}-")     # resume
        self.assertEqual(b[:n - 1000], PAYLOAD[1000:])

    def test_android_version(self):
        self.assertEqual(self.pub()["android"], "")
        package(self.pkg, "2")
        ota_publish.publish(self.pkg, self.root, "board", "none", "2", android="17 QPR2")
        self.assertEqual(json.loads(self.get("/board/none/latest.json")[1])["android"], "17 QPR2")

    def test_ranges(self):
        m = self.pub()
        f, size = "/board/none/" + m["file"], m["file_size"]
        with open(self.pkg, "rb") as i:
            whole = i.read()
        self.assertEqual(self.get(f)[1], whole)
        self.assertEqual(self.get(f, Range="bytes=-10")[1], whole[-10:])
        self.assertEqual(self.get(f, Range=f"bytes=5-{size + 99}")[1], whole[5:])
        for bad in (f"bytes={size}-", "bytes=9-3", "bytes=-0"):
            self.assertEqual(self.get(f, Range=bad)[0].status, 416, bad)
        r, b = self.get(f, method="HEAD")
        self.assertEqual((r.status, r.getheader("Content-Length"), b), (200, str(size), b""))

    def test_only_published_files(self):
        self.pub()
        write(os.path.join(self.t.name, "secret.json"), "{}")
        write(os.path.join(self.root, "board", "none", "x.txt"), "x")
        os.symlink(os.path.join(self.t.name, "secret.json"), os.path.join(self.root, "board", "none", "link.json"))
        for p in ("/", "/board/none/", "/board/none/x.txt", "/board/none/link.json", "/board/../secret.json",
                  "/board/none/../../../secret.json", "/board/%2e%2e/secret.json", "/board/none/..%2f..%2fsecret.json",
                  "/board/other/latest.json", "/board/none/latest.json.part"):
            self.assertEqual(self.get(p)[0].status, 404, p)
        self.assertEqual(self.get("/board/none/latest.json", method="POST")[0].status, 501)

    def test_refused_packages(self):
        for kw in ({"stored": False}, {"kind": "BLOCK"}, {"size": 7}):
            with self.assertRaises(ValueError):
                self.pub(**kw)
        package(self.pkg, "1")
        with self.assertRaises(ValueError):
            ota_publish.publish(self.pkg, self.root, "board", "none", "2")
        with self.assertRaises(ValueError):
            ota_publish.publish(self.pkg, self.root, "../x", "none", "1")
        self.assertEqual(self.get("/board/none/latest.json")[0].status, 404)

    def test_github(self):
        m = self.pub()
        folder = os.path.join(self.root, "board", "none")
        repo, cert, other = (os.path.join(self.t.name, n) for n in ("repo", "own.pem", "other.pem"))
        os.makedirs(os.path.join(repo, ".git"))
        write(cert, "own certificate\n")
        write(other, "test key\n")
        out = os.path.join(repo, "ota", "board", "none", "latest.json")
        for a in ((folder, "me/devices", "r1", repo, other), (folder, "me/devices", "../r1", repo, cert),
                  (folder, "devices", "r1", repo, cert), (folder, "me/devices", "r1", self.t.name, cert)):
            with self.assertRaises(ValueError):
                ota_github.prepare(*a)
        limit, ota_github.LIMIT = ota_github.LIMIT, m["file_size"]
        with self.assertRaises(ValueError):
            ota_github.prepare(folder, "me/devices", "r1", repo, cert)
        ota_github.LIMIT = limit
        self.assertFalse(os.path.exists(out))
        ota_github.prepare(folder, "me/devices", "r1", repo, cert)
        with open(out) as f:
            g = json.load(f)
        self.assertEqual(g.pop("url"), "https://github.com/me/devices/releases/download/r1/" + m["file"])
        self.assertEqual(g, m)
        with open(os.path.join(folder, m["file"]), "ab") as f:      # not the package latest.json describes
            f.write(b"x")
        with self.assertRaises(ValueError):
            ota_github.prepare(folder, "me/devices", "r2", repo, cert)

    def test_keeps_two(self):
        other = os.path.join(self.root, "board", "none", "mine.zip")
        for i, v in enumerate(("1", "2", "3")):
            m = self.pub(v)
            os.utime(os.path.join(self.root, "board", "none", m["file"]), (i, i))
            write(other)
        self.assertEqual(sorted(os.listdir(os.path.dirname(other))),
                         ["board-none-2.zip", "board-none-3.zip", "latest.json", "mine.zip"])


if __name__ == "__main__":
    unittest.main()