#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Update an AOSP 17 SD card that already has the A16 layout (written once with a17_sd_write.sh/.ps1): writes only
# the partitions asked for from the images next to this script (out_amd_<target>/deploy from a17_7_sd_images.sh),
# instead of the whole 12 GB image. Windows: a17_sd_update.ps1 / update_sd_windows.cmd do the same.
#   sudo ./a17_sd_update.sh [options] [/dev/sdX] [parts...]
# parts (default: boot vendor_boot super):
#   boot         boot.img        -> boot_a + boot_b                (kernel + generic ramdisk)
#   vendor_boot  vendor_boot.img -> vendor_boot_a + vendor_boot_b  (device tree + first stage fstab)
#   super        super.img       -> super   (system, vendor, system_ext, product, slots a and b; sparse image)
# Both slots get the same images: U-Boot boots a and falls back to b.
#   bootbin      BOOT.BIN        -> FAT partition "boot" (FSBL, PMU firmware, ATF, U-Boot)
#   all          all four
# misc is always zeroed: U-Boot then boots slot a again and a pending "boot recovery" request is gone.
# Options: -w  also erase user data (zero metadata and the start of userdata; Android formats both on the next boot)
#          -y  no questions   -n  skip the read-back check
# The card is found by its GPT partition names (boot misc boot_a boot_b vendor_boot_a vendor_boot_b metadata super
# userdata); any other card is refused: write it with a17_sd_write.sh first.
set -e
HERE=$(cd "$(dirname "$0")"; pwd)
YES=; VERIFY=1; WIPE=
while getopts "ynw" o; do
    case $o in y) YES=1 ;; n) VERIFY= ;; w) WIPE=1 ;; *) sed -n '2,18p' "$0"; exit 1 ;; esac
done
shift $((OPTIND - 1))
DEV=
case "$1" in /dev/*) DEV=$1; shift ;; esac
PARTS="$*"; [ -n "$PARTS" ] || PARTS="boot vendor_boot super"
PARTS=${PARTS//all/boot vendor_boot super bootbin}
fail() { echo "ERROR: $*" >&2; exit 1; }
for p in $PARTS; do case $p in boot|vendor_boot|super|bootbin) ;; *) fail "unknown part '$p' (boot vendor_boot super bootbin all)" ;; esac; done
[ "$(id -u)" = 0 ] || fail "run with sudo"
command -v python3 > /dev/null || fail "needs python3"

declare -A FILE=([boot]=boot.img [vendor_boot]=vendor_boot.img [super]=super.img [bootbin]=BOOT.BIN)
for p in $PARTS; do [ -f "$HERE/${FILE[$p]}" ] || fail "missing $HERE/${FILE[$p]}"; done
if [ -f "$HERE/SHA256SUMS" ]; then
    ( cd "$HERE" && for p in $PARTS; do grep " ${FILE[$p]}\$" SHA256SUMS; done | sha256sum -c --quiet ) ||
        fail "images do not match SHA256SUMS (damaged copy?)"
fi

# candidate disks: whole disks, removable or USB/MMC/SD, <= 512 GB, not the system disk (as a17_sd_write.sh)
SYS=$(lsblk -no PKNAME "$(findmnt -no SOURCE /)" 2>/dev/null || true)
cands() {
    lsblk -dnbPo NAME,TYPE,RM,TRAN,SIZE | while read -r line; do
        local NAME= TYPE= RM= TRAN= SIZE=
        eval "$line"
        [ "$TYPE" = disk ] || continue
        [ "$RM" = 1 ] || [ "$TRAN" = usb ] || [ "$TRAN" = mmc ] || [[ $NAME == mmcblk* ]] || continue
        [ "${SIZE:-0}" -ge $((1024 * 1024 * 1024)) ] && [ "${SIZE:-0}" -le $((512 * 1024 * 1024 * 1024)) ] || continue
        [ "$NAME" = "$SYS" ] && continue
        echo "/dev/$NAME"
    done
}
mapfile -t CANDS < <(cands)
[ -n "$A17_SD_TEST_DEV" ] && CANDS+=("$A17_SD_TEST_DEV")   # testing only: accept this device too (e.g. a loop device)
if [ -z "$DEV" ]; then
    [ ${#CANDS[@]} = 0 ] && fail "no SD card found: insert the card and run again"
    echo "SD/USB disks:"
    lsblk -do NAME,SIZE,TRAN,MODEL "${CANDS[@]}"
    read -r -p "Device of the SD card to update, e.g. ${CANDS[0]} (Enter = cancel): " DEV
    [ -n "$DEV" ] || { echo cancelled; exit 0; }
fi
DEV=$(readlink -f "$DEV")
printf '%s\n' "${CANDS[@]}" | grep -qx "$DEV" || fail "$DEV is not one of the SD/USB disks (run without arguments to list)"

# partition table: name start size (bytes), checked against the A16 layout
TABLE=$(python3 -I - "$DEV" << 'EOF'
import struct, sys
want = ['boot', 'misc', 'boot_a', 'boot_b', 'vendor_boot_a', 'vendor_boot_b', 'metadata', 'super', 'userdata']
with open(sys.argv[1], 'rb') as f:
    f.seek(512); h = f.read(92)
    if h[:8] != b'EFI PART': sys.exit('ERROR: no GPT on %s: not an A16 card, write it with a17_sd_write.sh first' % sys.argv[1])
    lba, n, esz = struct.unpack_from('<QII', h, 72)
    f.seek(lba * 512); raw = f.read(n * esz)
parts = []
for i in range(n):
    e = raw[i * esz:(i + 1) * esz]
    if e[:16] == bytes(16): continue
    first, last = struct.unpack_from('<QQ', e, 32)
    parts.append((e[56:128].decode('utf-16-le').rstrip('\0'), first * 512, (last - first + 1) * 512))
names = [p[0] for p in parts]
if names != want: sys.exit('ERROR: partitions %s are not the A16 layout %s: write the card with a17_sd_write.sh first' % (names, want))
for p in parts: print('%s %d %d' % p)
EOF
) || exit 1
declare -A START SIZE
while read -r name start size; do START[$name]=$start; SIZE[$name]=$size; done <<< "$TABLE"

if [ -z "$YES" ] && [ -z "$WIPE" ]; then
    read -r -p "Also erase user data (apps, settings; Android starts like new)? [y/N] " a
    case "$a" in y|Y|yes) WIPE=1 ;; esac
fi
echo
lsblk -o NAME,SIZE,TYPE,FSTYPE,LABEL,PARTLABEL,MOUNTPOINT "$DEV"
echo
echo "On $DEV:"
for p in $PARTS; do
    case $p in bootbin) echo "  BOOT.BIN -> FAT partition 'boot'" ;; super) echo "  super.img -> super" ;; *) echo "  ${FILE[$p]} -> ${p}_a, ${p}_b" ;; esac
done
echo "  zero misc (boot slot a)"
[ -n "$WIPE" ] && echo "  erase user data (metadata, userdata)"
if [ -z "$YES" ]; then
    read -r -p "Type yes to continue: " ok
    [ "$ok" = yes ] || { echo cancelled; exit 0; }
fi
for p in $(lsblk -lnpo NAME,MOUNTPOINT "$DEV" | awk '$2 != "" {print $1}'); do umount "$p"; done

# raw writes: jobs "file partition", "zero partition bytes"
JOBS=()
for p in $PARTS; do case $p in boot|vendor_boot) JOBS+=("$HERE/${FILE[$p]} ${p}_a" "$HERE/${FILE[$p]} ${p}_b") ;; super) JOBS+=("$HERE/super.img super") ;; esac; done
JOBS+=("zero misc ${SIZE[misc]}")
[ -n "$WIPE" ] && JOBS+=("zero metadata ${SIZE[metadata]}" "zero userdata $((64 << 20))")
python3 -I - "$DEV" "$VERIFY" "$TABLE" "$(printf '%s\n' "${JOBS[@]}")" << 'EOF'
import fcntl, hashlib, os, struct, sys, time
dev, verify = sys.argv[1], sys.argv[2] == '1'
part = {l.split()[0]: (int(l.split()[1]), int(l.split()[2])) for l in sys.argv[3].splitlines()}
fd = os.open(dev, os.O_RDWR)
done = []                                   # (offset, length) written, for the read-back check
h = hashlib.sha256()
def put(off, b):
    os.pwrite(fd, b, off); h.update(b); done.append((off, len(b)))
def zeros(off, n):
    z = bytes(4 << 20)
    while n:
        k = min(n, len(z)); put(off, z[:k]); off += k; n -= k
def write_file(src, name):
    base, limit = part[name]
    t0 = time.time()
    with open(src, 'rb') as f:
        hdr = f.read(28)
        if struct.unpack_from('<I', hdr)[0] == 0xED26FF3A:          # Android sparse image
            magic, major, minor, fhs, chs, bsz, tblk, tchunk, _ = struct.unpack('<IHHHHIIII', hdr)
            if tblk * bsz > limit: sys.exit('ERROR: %s is larger than %s' % (src, name))
            f.seek(fhs); off = 0
            for _ in range(tchunk):
                ctype, _, csz, tsz = struct.unpack('<HHII', f.read(12)); f.seek(chs - 12, 1)
                n = csz * bsz
                if ctype == 0xCAC1:                                 # raw
                    o, left = off, n
                    while left:
                        b = f.read(min(left, 4 << 20)); put(base + o, b); o += len(b); left -= len(b)
                elif ctype == 0xCAC2:                               # fill
                    pat = f.read(4); blk = pat * (min(n, 4 << 20) // 4); o, left = off, n
                    while left:
                        k = min(left, len(blk)); put(base + o, blk[:k]); o += k; left -= k
                elif ctype == 0xCAC3: pass                          # don't care
                elif ctype == 0xCAC4: f.read(4)                     # crc32
                else: sys.exit('ERROR: bad sparse chunk type %x in %s' % (ctype, src))
                off += n
        else:
            size = os.path.getsize(src)
            if size > limit: sys.exit('ERROR: %s is larger than %s' % (src, name))
            f.seek(0); off = 0
            while True:
                b = f.read(4 << 20)
                if not b: break
                if len(b) % 512: b += bytes(512 - len(b) % 512)
                put(base + off, b); off += len(b)
            zeros(base + off, limit - off)                          # rest of the partition as on a new card
    print('  %-14s <- %s (%.0f s)' % (name, os.path.basename(src), time.time() - t0), flush=True)
for line in sys.argv[4].splitlines():
    a = line.split()
    if a[0] == 'zero':
        zeros(part[a[1]][0], min(int(a[2]), part[a[1]][1])); print('  %-14s zeroed' % a[1], flush=True)
    else:
        write_file(a[0], a[1])
print('  flushing to the card ...', flush=True)
os.fsync(fd)
if verify:
    fcntl.ioctl(fd, 0x1261)                 # BLKFLSBUF: read from the card itself, not the cache
    r = hashlib.sha256()
    for off, n in done: r.update(os.pread(fd, n, off))
    if r.digest() != h.digest(): sys.exit('ERROR: what the card reads back differs from what was written: bad card or reader')
    print('checked: the card reads back correctly (%d MiB)' % (sum(n for _, n in done) >> 20))
if not done: sys.exit('ERROR: nothing was written')
def gpt_to_end(fd):
    # The image is smaller than the card: move the backup GPT (entries + header) to the card's last sectors and
    # point the primary header at it, as `sgdisk -e`; else the kernel logs "GPT: Use GNU Parted to correct GPT
    # errors" at every boot. Partitions are unchanged (only last_usable_lba grows). Also fixes older cards.
    import zlib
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

if [[ " $PARTS " == *" bootbin "* ]]; then
    P1=$(lsblk -lnpo NAME,PARTN "$DEV" 2>/dev/null | awk '$2 == 1 {print $1}')
    [ -n "$P1" ] || { blockdev --rereadpt "$DEV" 2>/dev/null || partprobe "$DEV" || true; udevadm settle; \
                      P1=$(lsblk -lnpo NAME,PARTN "$DEV" | awk '$2 == 1 {print $1}'); }
    [ -b "$P1" ] || fail "no partition 1 device for $DEV"
    [ "$(blockdev --getsize64 "$P1")" = "${SIZE[boot]}" ] || fail "$P1 is not the GPT 'boot' partition"
    M=$(mktemp -d)
    mount -t vfat "$P1" "$M"
    cp -f "$HERE/BOOT.BIN" "$M/BOOT.BIN"
    sync
    cmp "$HERE/BOOT.BIN" "$M/BOOT.BIN"
    # KV260 PL design (2026-12-17): pl.bin + pl.scr when the package has them (a17_7_sd_images.sh); a package
    # without them (CPU only) takes them off the card
    for f in pl.bin pl.scr; do
        if [ -f "$HERE/$f" ]; then cp -f "$HERE/$f" "$M/$f"; sync; cmp "$HERE/$f" "$M/$f"; echo "  boot (FAT)     <- $f"
        elif [ -f "$M/$f" ]; then rm -f "$M/$f"; echo "  boot (FAT)     $f removed (no PL design in this package)"; fi
    done
    sync
    umount "$M"; rmdir "$M"
    echo "  boot (FAT)     <- BOOT.BIN"
fi
echo "Done. Eject the card and put it in the board."
