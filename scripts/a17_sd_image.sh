#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Make the SD-card package for a new (empty) card: AOSP 17 only, real A/B, no Ubuntu. a17_7_sd_images.sh runs this.
# No root needed (sgdisk on a file, FAT via mtools). The package folder is what other users get:
#   <product>_a17_sd.img.zip (+ .sha256 of the unpacked image), README.md (filled in from sdcard/README.md),
#   write_sd_windows.cmd + a17_sd_write.ps1 (Windows, double-click), a17_sd_write.sh (Linux, sudo)
# The card must be at least as big as the image (default 4 GiB userdata: 12.3 GiB, fits 16 GB cards).
#
# Usage: a17_sd_image.sh <image dir from a17_7_sd_images.sh> [package dir, default <image dir>/../sdcard]
#        USERDATA_MB=<n> (default 4096; f2fs, formatted by Android on first boot), KEEP_IMG=1 keeps the raw .img
#
# Layout (512-byte sectors, 1 MiB aligned):
#   1 boot (FAT32, 128M, BOOT.BIN)   2 misc 1M   3 boot_a 64M   4 boot_b 64M   5 vendor_boot_a 32M
#   6 vendor_boot_b 32M   7 metadata 16M   8 super 8G   9 userdata USERDATA_MB
# Hybrid MBR as on the dual-boot card (a17_sd_hybrid_gpt.sh): slot 1 = FAT (the boot ROM reads BOOT.BIN from it),
# slot 2 = 0xEE from LBA 1 (Linux and U-Boot then use the GPT; partitions found by name).
# Both slots get the same boot.img and vendor_boot.img, super.img has both slots filled (a17_7_sd_images.sh);
# misc, metadata and userdata stay zero (U-Boot ANDROID_AB starts with slot a and falls back to b; metadata and
# userdata are formattable).

set -e
SRC=$(cd $(dirname $0); pwd)
IMG=$(readlink -f ${1:?usage: $0 <image dir from a17_7_sd_images.sh> [package dir]})
for f in boot.img vendor_boot.img super.img BOOT.BIN BUILD_INFO; do [ -f $IMG/$f ] || { echo "missing $IMG/$f"; exit 1; }; done
PRODUCT=$(sed -n 's/^PRODUCT=//p' $IMG/BUILD_INFO)
PKG=${2:-$(dirname $IMG)/sdcard}
OUT=$PKG/${PRODUCT}_a17_sd.img
USERDATA_MB=${USERDATA_MB:-4096}
rm -rf $PKG; mkdir -p $PKG
[ -f $IMG/SHA256SUMS ] && ( cd $IMG && sha256sum -c --quiet SHA256SUMS )
for t in sgdisk mkfs.vfat mcopy python3; do command -v $t > /dev/null || { echo "need $t (sudo apt install gdisk dosfstools mtools)"; exit 1; }; done

MB=2048   # sectors per MiB
# name size_MiB type
PARTS="boot:128:0700 misc:1:8300 boot_a:64:8300 boot_b:64:8300 vendor_boot_a:32:8300 vendor_boot_b:32:8300
       metadata:16:8300 super:8192:8300 userdata:$USERDATA_MB:8300"
start=$MB; ARGS=""; n=0
declare -A START SIZE
for p in $PARTS; do
    IFS=: read name mib type <<< "$p"; n=$((n + 1))
    size=$((mib * MB))
    ARGS="$ARGS -n $n:$start:$((start + size - 1)) -t $n:$type -c $n:$name"
    START[$name]=$start; SIZE[$name]=$size
    start=$((start + size))
done
TOTAL=$((start + MB))   # 1 MiB for the backup GPT
rm -f $OUT
truncate -s $((TOTAL * 512)) $OUT
sgdisk -o $ARGS $OUT > /dev/null
sgdisk -v $OUT | grep -q "No problems found" || { sgdisk -v $OUT; exit 1; }

# hybrid MBR: slot 1 FAT32 LBA (0x0C, active), slot 2 0xEE LBA 1..2047, random disk signature
python3 - $OUT ${START[boot]} ${SIZE[boot]} << 'EOF'
import os, struct, sys
img, start, size = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(img, 'r+b') as f:
    mbr = bytearray(f.read(512))
    mbr[440:444] = os.urandom(4)
    mbr[444:446] = b'\0\0'
    chs = bytes([0xFE, 0xFF, 0xFF])
    mbr[446:462] = bytes([0x80]) + chs + bytes([0x0C]) + chs + struct.pack('<II', start, size)
    mbr[462:478] = bytes([0x00, 0x00, 0x02, 0x00, 0xEE]) + chs + struct.pack('<II', 1, 2047)
    mbr[478:510] = bytes(32)
    mbr[510:512] = b'\x55\xaa'
    f.seek(0); f.write(mbr)
print('hybrid MBR: FAT32 + 0xEE')
EOF

# FAT32 boot partition with BOOT.BIN
FAT=$OUT.fat
rm -f $FAT
truncate -s $((SIZE[boot] * 512)) $FAT
mkfs.vfat -F 32 -S 512 -s 1 -n BOOT $FAT > /dev/null
mcopy -i $FAT $IMG/BOOT.BIN ::BOOT.BIN
# KV260 PL design (2026-12-17): bitstream + U-Boot script, the QSPI U-Boot loads them (a17_7_sd_images.sh, kv260_pl.conf)
for f in pl.bin pl.scr; do [ -f $IMG/$f ] && mcopy -i $FAT $IMG/$f ::$f && echo "FAT: $f"; done
dd if=$FAT of=$OUT bs=512 seek=${START[boot]} conv=notrunc,sparse status=none
rm -f $FAT

put() {   # <file> <partition>
    local f=$1 p=$2 sz=$(stat -c %s $1)
    [ $sz -le $((SIZE[$p] * 512)) ] || { echo "$f larger than $p"; exit 1; }
    if [ "$(od -An -tx4 -N4 $f | tr -d ' ')" = "ed26ff3a" ]; then
        python3 - $f $OUT $((START[$p] * 512)) $((SIZE[$p] * 512)) << 'EOF'
import struct, sys
src, dst, base, limit = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
with open(src, 'rb') as f, open(dst, 'r+b') as o:
    magic, major, minor, fhs, chs, bsz, tblk, tchunk, _ = struct.unpack('<IHHHHIIII', f.read(28))
    assert magic == 0xED26FF3A and major == 1, 'not an Android sparse image'
    assert tblk * bsz <= limit, 'sparse image larger than the partition'
    f.seek(fhs)
    off = 0
    for _ in range(tchunk):
        ctype, _, csz, tsz = struct.unpack('<HHII', f.read(12))
        f.seek(chs - 12, 1)
        n = csz * bsz
        if ctype == 0xCAC1:                     # raw
            o.seek(base + off)
            left = n
            while left:
                b = f.read(min(left, 4 << 20)); o.write(b); left -= len(b)
        elif ctype == 0xCAC2:                   # fill
            pat = f.read(4)
            if pat != b'\0\0\0\0':              # zero fill: the image is already zero there
                o.seek(base + off)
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
print('  sparse: %d blocks of %d' % (tblk, bsz))
EOF
    else
        dd if=$f of=$OUT bs=512 seek=${START[$p]} conv=notrunc,sparse status=none
    fi
    echo "  $p <- $(basename $f)"
}
put $IMG/boot.img boot_a
put $IMG/boot.img boot_b
put $IMG/vendor_boot.img vendor_boot_a
put $IMG/vendor_boot.img vendor_boot_b
put $IMG/super.img super

sgdisk -p $OUT | tail -n +7
echo "image: $OUT ($((TOTAL / 2048)) MiB, card must be >= that)"
( cd $PKG && sha256sum $(basename $OUT) ) | tee $OUT.sha256
SHA=$(cut -d' ' -f1 $OUT.sha256)

# .zip (deflate, zip64): a17_sd_write.ps1/.sh, Rufus and balenaEtcher read it directly
python3 - $OUT << 'EOF'
import os, sys, zipfile
img = sys.argv[1]
with zipfile.ZipFile(img + '.zip', 'w', zipfile.ZIP_DEFLATED, compresslevel=1) as z:
    with open(img, 'rb') as f, z.open(os.path.basename(img), 'w', force_zip64=True) as o:
        while True:
            b = f.read(8 << 20)
            if not b: break
            o.write(b)
print('zip: %s (%d MiB)' % (img + '.zip', os.path.getsize(img + '.zip') >> 20))
EOF
[ "${KEEP_IMG:-0}" = 1 ] || rm -f $OUT

# writers + README (Windows files with CRLF)
cp -f $SRC/sdcard/a17_sd_write.sh $PKG/; chmod +x $PKG/a17_sd_write.sh
# KV260: the same image onto the production SOM's eMMC, run on the board (2026-12-24)
case $PRODUCT in kv260*) cp -f $SRC/sdcard/a17_emmc_write.sh $PKG/; chmod +x $PKG/a17_emmc_write.sh ;; esac
for f in write_sd_windows.cmd a17_sd_write.ps1; do sed 's/\r$//; s/$/\r/' $SRC/sdcard/$f > $PKG/$f; done
info() { sed -n "s/^$1=//p" $IMG/BUILD_INFO; }
case $PRODUCT in
    zcu104) DESC="AMD ZCU104, DisplayPort" ;;
    *) DESC="$PRODUCT" ;;
esac
sed -e "s|@@PRODUCT@@|$PRODUCT|; s|@@DESCRIPTION@@|$DESC|; s|@@FINGERPRINT@@|$(info FINGERPRINT)|" \
    -e "s|@@DATE@@|$(info DATE)|; s|@@IMAGE@@|$(basename $OUT).zip|; s|@@SIZE@@|$((TOTAL / 2048)) MiB|" \
    -e "s|@@SHA256@@|$SHA|; s|@@USERDATA@@|$USERDATA_MB MiB|" $SRC/sdcard/README.md > $PKG/README.md
grep -q '@@' $PKG/README.md && { echo "README placeholders left"; exit 1; }
echo; ls -la $PKG
echo "SD-card package: $PKG (share the whole folder; README.md says what to do)"