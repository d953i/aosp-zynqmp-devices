# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
"""Register writes that differ between two psu_init.c of the same design (gen.tcl), per psu_init function, as the
table rows of bootfw/kv260/board.sh (KV260 DDR4-2400).
usage: python3 wdiff.py a/psu_init.c b/psu_init.c"""
import re, sys

pat = re.compile(r"PSU_Mask_Write\(\s*(\w+),\s*(0x[0-9A-Fa-f]+U),\s*(0x[0-9A-Fa-f]+U)\)")


def writes(f):
    s = open(f).read()
    return {m.group(1): pat.findall(m.group(2))
            for m in re.finditer(r"unsigned long (psu_\w+)\(void\)\s*\{(.*?)\n\}", s, re.S)}


a, b = writes(sys.argv[1]), writes(sys.argv[2])
for fn in a:
    wa, wb = a[fn], b.get(fn, [])
    if [w[:2] for w in wa] != [w[:2] for w in wb]:
        sys.exit("%s: other register sequence (not the same design?)" % fn)
    for x, y in zip(wa, wb):
        if x != y:
            print('    ("%s", "%s", "%s", "%s", "%s"),' % (fn, x[0], x[1], x[2], y[2]))
