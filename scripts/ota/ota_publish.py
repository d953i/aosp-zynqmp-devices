#!/usr/bin/env python3
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
"""Put an A/B OTA package (m otapackage) into the OTA server's folder: copy the .zip, then replace latest.json.

update_engine reads payload.bin straight out of the .zip over HTTP, so latest.json holds its offset and size there and
the lines of payload_properties.txt (hashes). Boards see the new package only when latest.json is replaced, in one step.
Usage: ota_publish.py PACKAGE.zip --product P --pl DESIGN|none --version V [--android "17 QPR2"] [--notes TEXT] [--root DIR] [--keep 2]
"""
import argparse
import json
import os
import re
import shutil
import struct
import sys
import zipfile


def entry_offset(path, info):
    """Where the data of an uncompressed zip entry starts (its local header has its own extra field length)."""
    if info.compress_type != zipfile.ZIP_STORED:
        raise ValueError(f"{info.filename} is compressed, it cannot be streamed")
    with open(path, "rb") as f:
        f.seek(info.header_offset)
        h = f.read(30)
    if h[:4] != b"PK\x03\x04":
        raise ValueError(f"no local header for {info.filename}")
    name, extra = struct.unpack("<HH", h[26:30])
    return info.header_offset + 30 + name + extra


def manifest(path, product, pl, version, notes, android=""):
    with zipfile.ZipFile(path) as z:
        meta = dict(l.split("=", 1) for l in z.read("META-INF/com/android/metadata").decode().splitlines() if "=" in l)
        props = [l for l in z.read("payload_properties.txt").decode().splitlines() if "=" in l]
        payload = z.getinfo("payload.bin")
    if meta.get("ota-type") != "AB":
        raise ValueError(f"not an A/B package: ota-type={meta.get('ota-type')}")
    if meta.get("post-build-incremental") != version:
        raise ValueError(f"the package is build {meta.get('post-build-incremental')}, not {version}")
    size = [p.split("=", 1)[1] for p in props if p.startswith("FILE_SIZE=")]
    if size != [str(payload.file_size)]:
        raise ValueError("FILE_SIZE in payload_properties.txt does not match payload.bin")
    return {
        "product": product,
        "pl": pl,
        "version": version,
        "timestamp": int(meta["post-timestamp"]),
        "android": android,
        "security_patch": meta.get("post-security-patch-level", ""),
        "notes": notes,
        "file": f"{product}-{pl}-{version}.zip",
        "file_size": os.path.getsize(path),
        "payload_offset": entry_offset(path, payload),
        "payload_size": payload.file_size,
        "payload_properties": props,
    }


def publish(path, root, product, pl, version, notes="", keep=2, android=""):
    for v in (product, pl, version):
        if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9._-]*", v):
            raise ValueError(f"bad name: {v!r}")
    m = manifest(path, product, pl, version, notes, android)
    d = os.path.join(root, product, pl)
    os.makedirs(d, exist_ok=True)
    need = m["file_size"] + (1 << 30)
    if shutil.disk_usage(d).free < need:
        raise ValueError(f"less than {need >> 30} GB free in {d}")
    target = os.path.join(d, m["file"])
    try:
        shutil.copyfile(path, target + ".part")
        os.replace(target + ".part", target)
    finally:
        if os.path.exists(target + ".part"):
            os.unlink(target + ".part")
    tmp = os.path.join(d, "latest.json.part")
    with open(tmp, "w") as f:
        json.dump(m, f, indent=2)
        f.write("\n")
    os.replace(tmp, os.path.join(d, "latest.json"))
    # only packages this script made here: <product>-<pl>-*.zip; a board may still be reading the previous one
    old = [os.path.join(d, n) for n in os.listdir(d)
           if n.startswith(f"{product}-{pl}-") and n.endswith(".zip") and n != m["file"]]
    old.sort(key=os.path.getmtime, reverse=True)
    for n in old[max(0, keep - 1):]:
        os.unlink(n)
        print("removed", n)
    return m


def main():
    p = argparse.ArgumentParser(description="publish an OTA package")
    p.add_argument("package")
    p.add_argument("--product", required=True)
    p.add_argument("--pl", required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--notes", default="")
    p.add_argument("--android", default="", help="Android version the OTAUpdate app shows")
    p.add_argument("--root", default=os.path.expanduser("~/ota_zynqmp"))
    p.add_argument("--keep", type=int, default=2)
    a = p.parse_args()
    try:
        m = publish(a.package, a.root, a.product, a.pl, a.version, a.notes, a.keep, a.android)
    except (ValueError, KeyError, OSError, zipfile.BadZipFile) as e:
        sys.exit(f"not published: {e}")
    print(f"published {m['file']} ({m['file_size'] / 1e6:.0f} MB) in {a.root}/{a.product}/{a.pl}")


if __name__ == "__main__":
    main()