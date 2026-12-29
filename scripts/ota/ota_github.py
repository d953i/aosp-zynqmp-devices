#!/usr/bin/env python3
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
"""Prepare a published OTA package (a17_8_ota.sh) for a GitHub release: nothing is uploaded, this only makes files.

The OTAUpdate app reads ota/<product>/<PL design>/latest.json from the branch of the repository; the package itself is a
file of a release, which latest.json names. It is refused if it is not signed with the own key, or too big for GitHub.
Usage: ota_github.py ~/ota_zynqmp/<product>/<PL design> --repo OWNER/REPO --tag TAG --checkout DIR [--cert FILE]
  1. upload the package named at the end to the release TAG and publish the release
  2. only then commit and push the changed latest.json in DIR: from that moment boards see the update
"""
import argparse
import hashlib
import json
import os
import re
import sys
import zipfile

LIMIT = 2 << 30     # GitHub: a file of a release has to be smaller than 2 GiB
NAME = r"[A-Za-z0-9_][A-Za-z0-9._-]*"


def prepare(folder, repo, tag, checkout, cert):
    if not re.fullmatch(f"{NAME}/{NAME}", repo) or not re.fullmatch(NAME, tag):
        raise ValueError(f"bad repository or tag: {repo} {tag}")
    if not os.path.isdir(os.path.join(checkout, ".git")):
        raise ValueError(f"{checkout} is not a checkout of the repository")
    with open(os.path.join(folder, "latest.json")) as f:
        m = json.load(f)
    for v in (m["product"], m["pl"], m["file"]):
        if not re.fullmatch(NAME, v):
            raise ValueError(f"bad name: {v!r}")
    pkg = os.path.join(folder, m["file"])
    size = os.path.getsize(pkg)
    if size != m["file_size"]:
        raise ValueError(f"{m['file']} has {size} bytes, latest.json says {m['file_size']}")
    if size >= LIMIT:
        raise ValueError(f"{m['file']} is too big for a GitHub release ({size} bytes)")
    with open(cert, "rb") as f:
        own = f.read()
    with zipfile.ZipFile(pkg) as z:
        if z.read("META-INF/com/android/otacert").split() != own.split():
            raise ValueError(f"{m['file']} is not signed with the key of {cert}")
    m["url"] = f"https://github.com/{repo}/releases/download/{tag}/{m['file']}"
    d = os.path.join(checkout, "ota", m["product"], m["pl"])
    os.makedirs(d, exist_ok=True)
    out = os.path.join(d, "latest.json")
    with open(out + ".part", "w", newline="\n") as f:
        json.dump(m, f, indent=2)
        f.write("\n")
    os.replace(out + ".part", out)
    return m, pkg, out


def main():
    p = argparse.ArgumentParser(description="prepare an OTA package for a GitHub release")
    p.add_argument("folder", help="folder of the published package, with its latest.json")
    p.add_argument("--repo", required=True, help="OWNER/REPO")
    p.add_argument("--tag", required=True, help="tag of the release")
    p.add_argument("--checkout", required=True, help="checkout of the repository, on the branch the app reads")
    p.add_argument("--cert", default=os.path.expanduser("~/.android-certs/ota.x509.pem"))
    a = p.parse_args()
    try:
        m, pkg, out = prepare(a.folder, a.repo, a.tag, a.checkout, a.cert)
        h = hashlib.sha256()
        with open(pkg, "rb") as f:
            while b := f.read(1 << 20):
                h.update(b)
    except (ValueError, KeyError, OSError, zipfile.BadZipFile) as e:
        sys.exit(f"not prepared: {e}")
    print(f"1. upload to the release {a.tag} and publish it: {pkg}\n   sha256 {h.hexdigest()}")
    print(f"2. then commit and push: {out}")


if __name__ == "__main__":
    main()
