#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# ZCU104 dual-boot SD: add a GPT (same sectors and partition numbers as the MBR layout) + hybrid MBR.
# MBR slot 1 = FAT BOOT (boot ROM), slot 2 = Ubuntu, slot 3 = 0xEE protective (LBA 1..2047), slot 4 empty.
# GPT: 1 boot, 2 ubuntu, 4 userdata, 5 system, 6 cache (no 3, as the MBR extended partition had).
# For this 128 GB card (249872384 sectors), layout from a8_sd_dualboot_hook.sh. Before: save sector 0 to
# /root/mbr_sector0_20261208.bin, e2fsck -f + resize2fs /dev/mmcblk0p4 17831424 (4k blocks) so p4 ends 1 MiB before the
# disk end (backup GPT). Run with sudo from the board's Ubuntu; DRY=1 = pretend. Done 2026-12-08: boot ROM, U-Boot 2022.01,
# Ubuntu 5.15 and Android 4.19 all boot from it (GPT used, by-partlabel names).
set -e
D=/dev/mmcblk0
N=$(blockdev --getsz $D)
[ "$N" = 249872384 ] || { echo "unexpected size $N"; exit 1; }
P=""; [ -n "$DRY" ] && P="--pretend"
sgdisk $P -g -o \
    -n 1:2048:264191           -t 1:0700 -c 1:boot \
    -n 2:264192:100927487      -t 2:8300 -c 2:ubuntu \
    -n 4:107218944:249870335   -t 4:8300 -c 4:userdata \
    -n 5:100929536:105123839   -t 5:8300 -c 5:system \
    -n 6:105125888:106174463   -t 6:8300 -c 6:cache \
    -p $D
[ -n "$DRY" ] && exit 0
# hybrid MBR from the saved original sector 0 (boot code, disk signature 0xe7a30b0c, slots 1/2 unchanged)
python3 - /root/mbr_sector0_20261208.bin $D << 'EOF'
import struct, sys
mbr = bytearray(open(sys.argv[1], 'rb').read())
assert len(mbr) == 512 and mbr[510:512] == b'\x55\xaa' and mbr[446+4] == 0x0b and mbr[462+4] == 0x83
ee = bytes([0x00, 0x00, 0x02, 0x00, 0xEE, 0xFF, 0xFF, 0xFF]) + struct.pack('<II', 1, 2047)
mbr[478:494] = ee              # slot 3: GPT protective, start LBA 1 (Linux/U-Boot hybrid detection)
mbr[494:510] = bytes(16)       # slot 4: empty (was Android data, now GPT only)
with open(sys.argv[2], 'r+b') as f:
    f.write(mbr); f.flush()
print("hybrid MBR written")
EOF
sync
sgdisk -v $D
dd if=$D bs=512 count=1 2>/dev/null | od -A d -t x1 -j 446 -N 66
