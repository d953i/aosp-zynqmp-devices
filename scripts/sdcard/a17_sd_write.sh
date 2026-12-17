#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Write the AOSP 17 SD-card image in this folder (*_a17_sd.img.zip from a17_sd_image.sh) to an SD card on Linux.
#   sudo ./a17_sd_write.sh               list removable/USB/MMC disks, ask which one to write
#   sudo ./a17_sd_write.sh /dev/sdX      write that card (still asks to confirm unless -y)
# Options: -y (no confirmation), -n (skip the read-back check), -i <image> (default: the one *_a17_sd.img.zip or
#          *_a17_sd.img next to this script). Needs python3 (standard on every distribution).
# Only whole disks that are removable or on USB/MMC/SD, not holding / or /boot, and no larger than 512 GB are taken.
# Partitions of the card that are mounted (desktop automount) are unmounted first.
set -e
HERE=$(cd "$(dirname "$0")"; pwd)
YES=; VERIFY=1; IMAGE=
while getopts "yni:" o; do
    case $o in y) YES=1 ;; n) VERIFY= ;; i) IMAGE=$OPTARG ;; *) sed -n '2,8p' "$0"; exit 1 ;; esac
done
shift $((OPTIND - 1))
DEV=$1
fail() { echo "ERROR: $*" >&2; exit 1; }

if [ -z "$IMAGE" ]; then
    mapfile -t found < <(ls "$HERE"/*_a17_sd.img.zip "$HERE"/*_a17_sd.img 2>/dev/null)
    [ ${#found[@]} = 0 ] && fail "no *_a17_sd.img.zip next to this script ($HERE)"
    [ ${#found[@]} -gt 1 ] && fail "several images here, pick one with -i: ${found[*]}"
    IMAGE=${found[0]}
fi
[ -f "$IMAGE" ] || fail "no image $IMAGE"
[ "$(id -u)" = 0 ] || fail "run with sudo"
command -v python3 > /dev/null || fail "needs python3"

# candidate disks: whole disks, removable or USB/MMC/SD, <= 512 GB, not the system disk
SYS=$(lsblk -no PKNAME "$(findmnt -no SOURCE /)" 2>/dev/null || true)
cands() {
    lsblk -dnbPo NAME,TYPE,RM,TRAN,SIZE | while read -r line; do   # key="value" pairs: TRAN may be empty
        local NAME= TYPE= RM= TRAN= SIZE=
        eval "$line"
        local name=$NAME type=$TYPE rm=$RM tran=$TRAN size=${SIZE:-0}
        [ "$type" = disk ] || continue
        [ "$rm" = 1 ] || [ "$tran" = usb ] || [ "$tran" = mmc ] || [[ $name == mmcblk* ]] || continue
        [ "$size" -ge $((1024 * 1024 * 1024)) ] && [ "$size" -le $((512 * 1024 * 1024 * 1024)) ] || continue   # 1..512 GB
        [ "$name" = "$SYS" ] && continue
        echo "/dev/$name"
    done
}
mapfile -t CANDS < <(cands)
[ -n "$A17_SD_TEST_DEV" ] && CANDS+=("$A17_SD_TEST_DEV")   # testing only: accept this device too (e.g. a loop device)
if [ -z "$DEV" ]; then
    [ ${#CANDS[@]} = 0 ] && fail "no SD card found: insert the card and run again"
    echo "SD/USB disks:"
    lsblk -do NAME,SIZE,TRAN,MODEL "${CANDS[@]}"
    read -r -p "Device of the SD card to write, e.g. ${CANDS[0]} (Enter = cancel): " DEV
    [ -n "$DEV" ] || { echo cancelled; exit 0; }
fi
DEV=$(readlink -f "$DEV")
printf '%s\n' "${CANDS[@]}" | grep -qx "$DEV" || fail "$DEV is not one of the SD/USB disks (run without arguments to list)"
for m in / /boot /boot/efi; do
    s=$(findmnt -no SOURCE $m 2>/dev/null || true)
    [ -n "$s" ] && [ "$(lsblk -no PKNAME "$s" 2>/dev/null)" = "$(basename $DEV)" ] && fail "$DEV holds $m"
done
echo
lsblk -o NAME,SIZE,TYPE,FSTYPE,LABEL,MOUNTPOINT "$DEV"
if [ -z "$YES" ]; then
    read -r -p "EVERYTHING on $DEV will be erased. Type yes to continue: " ok
    [ "$ok" = yes ] || { echo cancelled; exit 0; }
fi
for p in $(lsblk -lnpo NAME,MOUNTPOINT "$DEV" | awk '$2 != "" {print $1}'); do umount "$p"; done

python3 -I - "$IMAGE" "$DEV" "$VERIFY" << 'EOF'
import hashlib, os, sys, time, zipfile
img, dev, verify = sys.argv[1], sys.argv[2], sys.argv[3] == '1'
CH, MIB = 4 << 20, 1 << 20
if img.endswith('.zip'):
    z = zipfile.ZipFile(img)
    e = [i for i in z.infolist() if i.filename.endswith('.img')][0]
    size, src, shafile = e.file_size, z.open(e), img[:-4] + '.sha256'
else:
    size, src, shafile = os.path.getsize(img), open(img, 'rb'), img + '.sha256'
expect = open(shafile).read().split()[0].lower() if os.path.exists(shafile) else None
fd = os.open(dev, os.O_RDWR)
devsize = os.lseek(fd, 0, os.SEEK_END)
if size % MIB: sys.exit('ERROR: image size is not a multiple of 1 MiB')
if size > devsize: sys.exit('ERROR: the image (%.1f GB) does not fit this %.1f GB card' % (size / 1e9, devsize / 1e9))
print('writing %s (%.1f GB) to %s' % (os.path.basename(img), size / 1e9, dev))
h = hashlib.sha256(); pos = 0; t0 = time.time(); head = None; nxt = 0
def fill(f, n):
    b = bytearray()
    while len(b) < n:
        r = f.read(n - len(b))
        if not r: sys.exit('ERROR: image ended early')
        b += r
    return bytes(b)
while pos < size:
    b = fill(src, min(CH, size - pos))
    h.update(b)
    if pos == 0:                                  # MBR + GPT: written at the end
        head = b[:MIB]; os.pwrite(fd, b[MIB:], MIB)
    else:
        os.pwrite(fd, b, pos)
    pos += len(b)
    if pos >= nxt or pos == size:
        print('\r  %6d / %d MiB  %5.1f MB/s ' % (pos >> 20, size >> 20, pos / 1e6 / max(time.time() - t0, 1e-3)), end='', flush=True)
        nxt += 128 * MIB
os.pwrite(fd, head, 0)
print('\n  flushing to the card ...', flush=True)
os.fsync(fd)
got = h.hexdigest()
print('written in %d s' % (time.time() - t0))
if expect and got != expect: sys.exit("ERROR: the image's SHA256 differs from %s: the download is damaged, get it again" % shafile)
if verify:
    import fcntl
    fcntl.ioctl(fd, 0x1261)                       # BLKFLSBUF: drop cached blocks, read from the card itself
    h = hashlib.sha256(); pos = 0
    while pos < size:
        b = os.pread(fd, min(CH, size - pos), pos)
        if not b: sys.exit('ERROR: card ended early')
        h.update(b); pos += len(b)
        if pos % (512 * MIB) == 0 or pos == size: print('\r  checked %6d / %d MiB ' % (pos >> 20, size >> 20), end='', flush=True)
    print()
    if h.hexdigest() != got: sys.exit('ERROR: what the card reads back differs from what was written: bad card or reader')
    print('checked: the card reads back correctly')
def gpt_to_end(fd):
    # The image is smaller than the card: move the backup GPT (entries + header) to the card's last sectors and
    # point the primary header at it, as `sgdisk -e`; else the kernel logs "GPT: Use GNU Parted to correct GPT
    # errors" at every boot. Partitions are unchanged (only last_usable_lba grows).
    import struct, zlib
    S = 512
    last = os.lseek(fd, 0, os.SEEK_END) // S - 1
    h = bytearray(os.pread(fd, S, S))
    if h[:8] != b'EFI PART': return False
    hsz, = struct.unpack_from('<I', h, 12)
    alt, = struct.unpack_from('<Q', h, 32)
    if alt == last: return False
    elba, n, esz = struct.unpack_from('<QII', h, 72)
    es = -(-n * esz // S)
    ents = os.pread(fd, es * S, elba * S)
    def crc(b):
        struct.pack_into('<I', b, 16, 0); struct.pack_into('<I', b, 16, zlib.crc32(bytes(b[:hsz])))
    struct.pack_into('<Q', h, 32, last); struct.pack_into('<Q', h, 48, last - es - 1); crc(h)
    b = bytearray(h); struct.pack_into('<QQ', b, 24, last, 1); struct.pack_into('<Q', b, 72, last - es); crc(b)
    os.pwrite(fd, ents, (last - es) * S)
    os.pwrite(fd, bytes(b), last * S)
    os.pwrite(fd, bytes(h), S)
    if alt < last - es: os.pwrite(fd, bytes(S), alt * S)        # the old backup header in the middle of the card
    m = bytearray(os.pread(fd, S, 0))                           # protective MBR: 0xEE partition covers the card
    if m[450] == 0xEE: struct.pack_into('<I', m, 458, min(last, 0xFFFFFFFF)); os.pwrite(fd, bytes(m), 0)
    os.fsync(fd)
    return True
if gpt_to_end(fd): print('  backup GPT moved to the end of the card')
os.close(fd)
EOF
blockdev --rereadpt "$DEV" 2> /dev/null || partprobe "$DEV" 2> /dev/null || true
echo "Done. Eject the card (sync is done) and put it in the board."
