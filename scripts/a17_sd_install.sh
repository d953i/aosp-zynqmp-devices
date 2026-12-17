#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Install AOSP 17 on the ZCU104 dual-boot card (user 2026-12-08: replaces Android 8.1, keeps Ubuntu; real A/B).
# Run with sudo from the board's Ubuntu (root = /dev/mmcblk0p2):  sudo ./a17_sd_install.sh <dir from a17_7_sd_images.sh>
#
# Card (128 GB, 249872384 sectors, hybrid GPT/MBR from a17_sd_hybrid_gpt.sh):
#   before: 1 FAT "boot" (BOOT.BIN), 2 ubuntu, 4 userdata / 5 system / 6 cache = Android 8.1
#   after:  1 FAT, 2 ubuntu, 3 misc 1M, 4 boot_a 64M, 5 boot_b 64M, 6 vendor_boot_a 32M, 7 vendor_boot_b 32M,
#           8 metadata 16M, 9 super 8G (plain A/B: system_a/_b ...), 10 userdata (rest)
#   The hybrid MBR (slot 1 FAT, slot 2 Ubuntu, slot 3 0xEE) is saved first and put back after sgdisk.
# Writes boot.img + vendor_boot.img to both slots, super.img (both slots' logical partitions, a17_7_sd_images.sh);
# zeroes misc (U-Boot then starts from its default bootloader_control: slot a, b as fallback), metadata and the
# start of userdata (formattable).
# BOOT.BIN (A16 generic boot firmware, no bitstream) goes to p1 as BOOT_a16.BIN; with ACTIVATE=1 also as BOOT.BIN
# (the previous one kept as BOOT_prev.BIN). Android 8.1 files on p1 move to p1/backup_a8_<date>.
# DRY=1: show the partition table sgdisk would write and stop.

set -e
IMG=$(readlink -f ${1:?usage: sudo $0 <image dir>})
D=/dev/mmcblk0
[ "$(id -u)" = 0 ] || { echo "run with sudo"; exit 1; }
[ "$(blockdev --getsz $D)" = 249872384 ] || { echo "unexpected card size"; exit 1; }
[ "$(findmnt -no SOURCE /)" = ${D}p2 ] || { echo "run from the Ubuntu on ${D}p2"; exit 1; }
for f in boot.img vendor_boot.img super.img BOOT.BIN; do [ -f $IMG/$f ] || { echo "missing $IMG/$f"; exit 1; }; done
[ -f $IMG/SHA256SUMS ] && ( cd $IMG && sha256sum -c --quiet SHA256SUMS )
is_sparse() { [ "$(od -An -tx4 -N4 $1 | tr -d ' ')" = "ed26ff3a" ]; }
is_sparse $IMG/super.img || [ $(stat -c %s $IMG/super.img) -le $((8192*1024*1024)) ] || { echo "super.img > 8 GiB"; exit 1; }
for n in 3 4 5 6 7 8 9 10; do
    findmnt -rn -S ${D}p$n > /dev/null && { echo "${D}p$n is mounted"; exit 1; }
done

if sgdisk -i 9 $D 2>/dev/null | grep -q "Partition name: 'super'"; then
    echo "A16 A/B layout already there"
else
    P=""; [ -n "$DRY" ] && P="--pretend"
    MBR=/root/mbr_sector0_before_a17_$(date +%Y%m%d_%H%M%S).bin
    dd if=$D of=$MBR bs=512 count=1 status=none
    # remove the Android 8.1 partitions (and a previous non-A/B A16 layout, if any)
    DEL=""
    for n in 3 4 5 6 7 8 9 10; do sgdisk -i $n $D 2>/dev/null | grep -q "^Partition GUID code: [0-9A-F]" && DEL="$DEL -d $n"; done
    sgdisk $P $DEL \
        -n 3:100929536:100931583   -t 3:8300  -c 3:misc \
        -n 4:100931584:101062655   -t 4:8300  -c 4:boot_a \
        -n 5:101062656:101193727   -t 5:8300  -c 5:boot_b \
        -n 6:101193728:101259263   -t 6:8300  -c 6:vendor_boot_a \
        -n 7:101259264:101324799   -t 7:8300  -c 7:vendor_boot_b \
        -n 8:101324800:101357567   -t 8:8300  -c 8:metadata \
        -n 9:101357568:118134783   -t 9:8300  -c 9:super \
        -n 10:118134784:249870335  -t 10:8300 -c 10:userdata \
        -p $D
    [ -n "$DRY" ] && exit 0
    # put the hybrid MBR partition table (bytes 446..511) back if sgdisk replaced it
    python3 - $MBR $D << 'EOF'
import sys
old = open(sys.argv[1], 'rb').read()
with open(sys.argv[2], 'r+b') as f:
    cur = bytearray(f.read(512))
    if cur[446:512] != old[446:512]:
        cur[446:512] = old[446:512]
        f.seek(0); f.write(cur); f.flush()
        print("hybrid MBR partition table restored")
    else:
        print("hybrid MBR unchanged")
EOF
    sync
    partx -u $D || partprobe $D || true
    udevadm settle
fi
sgdisk -v $D
for n in misc boot_a boot_b vendor_boot_a vendor_boot_b metadata super userdata; do
    [ -b /dev/disk/by-partlabel/$n ] || { echo "/dev/disk/by-partlabel/$n missing: reboot Ubuntu and rerun"; exit 1; }
done

# raw images with dd; Android sparse images (super.img) with a small writer: raw and fill chunks are written,
# don't-care chunks skipped (unallocated super space)
write_sparse() {
    python3 - "$1" "$2" << 'EOF'
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
with open(src, 'rb') as f, open(dst, 'r+b') as o:
    magic, major, minor, fhs, chs, bsz, tblk, tchunk, _ = struct.unpack('<IHHHHIIII', f.read(28))
    assert magic == 0xED26FF3A and major == 1, 'not an Android sparse image'
    f.seek(fhs)
    off = 0
    for _ in range(tchunk):
        ctype, _, csz, tsz = struct.unpack('<HHII', f.read(12))
        f.seek(chs - 12, 1)
        n = csz * bsz
        if ctype == 0xCAC1:                     # raw
            o.seek(off)
            left = n
            while left:
                b = f.read(min(left, 4 << 20)); o.write(b); left -= len(b)
        elif ctype == 0xCAC2:                   # fill (4-byte pattern)
            pat = f.read(4)
            o.seek(off)
            blk = pat * (min(n, 4 << 20) // 4)
            left = n
            while left:
                k = min(left, len(blk)); o.write(blk[:k]); left -= k
        elif ctype == 0xCAC3:                   # don't care
            pass
        elif ctype == 0xCAC4:                   # crc32
            f.read(4)
        else:
            raise SystemExit('bad chunk type %x' % ctype)
        off += n
    o.flush()
print('sparse image written: %d blocks of %d' % (tblk, bsz))
EOF
    sync
}
w() {
    echo "writing $1 -> $2"
    if is_sparse $1; then write_sparse $1 /dev/disk/by-partlabel/$2
    else dd if=$1 of=/dev/disk/by-partlabel/$2 bs=4M conv=fsync status=none; fi
}
for s in a b; do
    w $IMG/boot.img boot_$s
    w $IMG/vendor_boot.img vendor_boot_$s
done
w $IMG/super.img super
dd if=/dev/zero of=/dev/disk/by-partlabel/misc bs=1M count=1 conv=fsync status=none
dd if=/dev/zero of=/dev/disk/by-partlabel/metadata bs=1M count=16 conv=fsync status=none
dd if=/dev/zero of=/dev/disk/by-partlabel/userdata bs=1M count=64 conv=fsync status=none

# p1 (FAT, nearly full): Android 8.1 files into a backup folder (moves, no extra space), A16 BOOT.BIN in
M=$(mktemp -d)
mount ${D}p1 $M
B=$M/backup_a8_$(date +%Y%m%d)
mkdir -p $B
for f in Image uramdisk.img zynqmp-zcu104-revC.dtb dualboot_hook.log BOOT_a8.BIN; do [ -f $M/$f ] && mv $M/$f $B/; done
rmdir $B 2>/dev/null || true
cp -f $IMG/BOOT.BIN $M/BOOT_a16.BIN
if [ -n "$ACTIVATE" ]; then
    cmp -s $M/BOOT.BIN $IMG/BOOT.BIN || mv -f $M/BOOT.BIN $M/BOOT_prev.BIN
    cp -f $IMG/BOOT.BIN $M/BOOT.BIN
    echo "BOOT.BIN = Android 17 (Ubuntu: BOOT_ubuntu.BIN)"
fi
sync; df -h $M | tail -1; ls -la $M; umount $M; rmdir $M
echo "done. Boot Android 17: BOOT.BIN = BOOT_a16.BIN on p1 (ACTIVATE=1 does it), reboot"
