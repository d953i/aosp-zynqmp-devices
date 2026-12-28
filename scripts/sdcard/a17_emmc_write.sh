#!/bin/sh
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Write a KV260 SD card image (*_a17_sd.img.zip, also the released ones) to the eMMC of the production SOM (SM-K26), so
# that Android starts without an SD card. Runs on the KV260 itself, in Android or in Linux on an SD card. Everything on
# the eMMC is erased; SD cards are never touched. Image and .sha256 file go next to each other:
#   Android (started from the SD card), from the PC:
#     adb root
#     adb push kv260_plc_a17_sd.img.zip kv260_plc_a17_sd.img.sha256 a17_emmc_write.sh /data/local/tmp/
#     adb shell -t sh /data/local/tmp/a17_emmc_write.sh /data/local/tmp/kv260_plc_a17_sd.img.zip
#   Linux:
#     sudo sh a17_emmc_write.sh kv260_plc_a17_sd.img.zip
# Options: -y (no confirmation), -n (no read-back check). Then power off, take the SD card out, power on.
# The QSPI boot firmware must be from 2026-12-24 or later (older ones start Android from an SD card only). It starts, in
# this order: an Android SD card; any other SD card (Linux); without a card Android on the eMMC.
#
# Differences to the card: new partition GUIDs (a card made from the same image can be in the board too), userdata up
# to the end of the eMMC, and pl.scr loads the PL design from mmc 0 (released pl.scr files name the SD card, mmc 1).
# POSIX sh with the tools that both systems have (Android: mksh, toybox). Not used: Android's sgdisk (cannot edit
# partitions), Android's unzip (no files over 4 GB). 

fail() { echo "ERROR: $*" >&2; exit 1; }
YES=; VERIFY=1
while getopts yn o; do case $o in y) YES=1 ;; n) VERIFY= ;; *) fail "options: -y -n" ;; esac; done
shift $((OPTIND - 1))
ZIP=$1
[ -n "$ZIP" ] && [ $# = 1 ] || fail "usage: a17_emmc_write.sh [-y] [-n] <image>_a17_sd.img.zip"
[ -f "$ZIP" ] || fail "no file $ZIP"
[ "$(id -u)" = 0 ] || fail "needs root (Android: adb root; Linux: sudo)"
for t in dd od gzip sha256sum blockdev losetup cmp; do
    command -v $t > /dev/null || fail "$t is missing"
done

# the eMMC: an mmc device of type MMC (cards are type SD)
D=/dev; [ -d /dev/block ] && [ -e /system/bin/sh ] && D=/dev/block
E=
for s in /sys/block/mmcblk[0-9]; do
    [ "$(cat $s/device/type 2>/dev/null)" = MMC ] && E=${s##*/}
done
[ -n "$A17_EMMC_TEST_DEV" ] && E=${A17_EMMC_TEST_DEV##*/}   # testing only (a loop device)
[ -n "$E" ] || fail "no eMMC found (the starter-kit SOM has none)"
DEV=$D/$E
[ -b $DEV ] || fail "no block device $DEV"
# not the disk of the running system
grep -q "^/dev/\(block/\)\{0,1\}${E}p\{0,1\}[0-9]* " /proc/mounts && fail "$DEV is in use (mounted): start the board from an SD card"
case $(readlink -f /dev/block/by-name/super 2>/dev/null) in $DEV*) fail "Android is running from $DEV: start the board from an SD card" ;; esac
case $(readlink -f "$(sed -n 's/.*root=\([^ ]*\).*/\1/p' /proc/cmdline)" 2>/dev/null) in $DEV*) fail "$DEV holds the running system" ;; esac

# little/big endian numbers and CRC32 with shell tools; octal escapes, dash's printf knows no \\x
byte() { printf "\\$(printf %03o "$1")"; }
le() { v=$1; n=$2; while [ $n -gt 0 ]; do byte $((v & 255)); v=$((v >> 8)); n=$((n - 1)); done; }   # <value> <bytes>
hex() { h=$1; while [ -n "$h" ]; do r=${h#??}; byte $((0x${h%"$r"})); h=$r; done; }                  # <hex digits>
crc() { gzip -c | tail -c 8 | od -An -tx4 -N4 | tr -d ' '; }                      # CRC32 as a number in hex (from gzip)
put() { dd of="$1" bs=1 seek=$2 conv=notrunc 2>/dev/null; }                       # <file> <offset> < data
num() { od -An -tu8 -j$2 -N8 "$1" | tr -d ' '; }                                  # <file> <offset>: 64 bit number
part() { dd if="$1" bs=$2 skip=$3 count=$4 2>/dev/null; }                         # <file> <block> <skip> <count>

W=$(mktemp -d "$(dirname "$ZIP")/emmc.XXXXXX") || fail "no temporary folder next to the image"
L=
trap 'umount "$W/fat" 2>/dev/null; [ -z "$L" ] || losetup -d $L; rm -f "$W"/*.bin; rmdir "$W/fat" "$W" 2>/dev/null' EXIT
trap 'exit 1' HUP INT TERM

# the .zip has one deflated file: its data with a gzip header and trailer (CRC32, size) around it, for gzip -dc
z() { od -An -tu$3 -j$2 -N$3 "$1" | tr -d ' '; }                                  # <file> <offset> <bytes>: number
tail -c 22 "$ZIP" > "$W/end.bin"
[ "$(z "$W/end.bin" 0 4)" = 101010256 ] || fail "$ZIP is not a complete .zip file"
tail -c +$(($(z "$W/end.bin" 16 4) + 1)) "$ZIP" | head -c 4096 > "$W/dir.bin"
[ "$(z "$W/dir.bin" 0 4)" = 33639248 ] && [ "$(z "$W/dir.bin" 10 2)" = 8 ] || fail "$ZIP: not an image .zip"
ZLEN=$(z "$W/dir.bin" 20 4); ZSIZE=24
if [ "$ZLEN" = 4294967295 ]; then      # zip64: sizes in the extra field
    X=$((46 + $(z "$W/dir.bin" 28 2)))
    [ "$(z "$W/dir.bin" $X 2)" = 1 ] || fail "$ZIP: not an image .zip"
    ZSIZE=$((X + 4)); ZLEN=$(z "$W/dir.bin" $((X + 12)) 8)
fi
head -c 30 "$ZIP" > "$W/loc.bin"
ZDATA=$((31 + $(z "$W/loc.bin" 26 2) + $(z "$W/loc.bin" 28 2)))
unpack() {
    { printf '\037\213\010\000\000\000\000\000\000\003'; tail -c +$ZDATA "$ZIP" | head -c $ZLEN
      dd if="$W/dir.bin" bs=1 skip=16 count=4; dd if="$W/dir.bin" bs=1 skip=$ZSIZE count=4; } 2>/dev/null | gzip -dc 2>/dev/null
}

# first MiB of the image: MBR + GPT; the backup GPT header's place gives the image size
unpack | dd of="$W/head.bin" bs=1024 count=1024 2>/dev/null
[ "$(dd if="$W/head.bin" bs=1 skip=512 count=8 2>/dev/null)" = "EFI PART" ] || fail "$ZIP: no SD card image inside"
[ "$(wc -c < "$W/head.bin")" -eq 1048576 ] || fail "$ZIP: image not readable"
SECT=$(($(num "$W/head.bin" 544) + 1))
MB=$((SECT / 2048))
DEVSECT=$(blockdev --getsz $DEV)
[ $((SECT % 2048)) = 0 ] || fail "unexpected image size ($SECT sectors)"
[ "$DEVSECT" -ge "$SECT" ] || fail "the image ($MB MiB) does not fit $DEV ($((DEVSECT / 2048)) MiB)"
# GPT: 128 entries of 128 bytes in sectors 2..33, partition 9 (entry 8) = userdata, the last one
[ "$(num "$W/head.bin" 584)" = 2 ] && [ "$(od -An -tu4 -j592 -N8 "$W/head.bin" | tr -s ' ' | sed 's/^ //')" = "128 128" ] &&
    [ "$(part "$W/head.bin" 1 2104 16 | tr -d '\000')" = userdata ] && [ -z "$(part "$W/head.bin" 128 17 1 | tr -d '\000')" ] ||
    fail "$ZIP: not the partition table of an Android 17 SD card image"
SHA=
[ -f "${ZIP%.zip}.sha256" ] && SHA=$(cut -d' ' -f1 "${ZIP%.zip}.sha256" | tr A-Z a-z)

echo "image:  $ZIP ($MB MiB unpacked)"
echo "target: $DEV, eMMC, $((DEVSECT / 2048)) MiB"
[ -n "$SHA" ] || echo "WARNING: no ${ZIP%.zip}.sha256: a damaged download cannot be detected"
if [ -z "$YES" ]; then
    printf 'EVERYTHING on the eMMC will be erased. Type yes to continue: '
    read -r ok
    [ "$ok" = yes ] || { echo cancelled; exit 0; }
fi

# the partition table goes last: an interrupted run leaves an eMMC without Android instead of a broken one
echo "writing (a few minutes) ..."
dd if=/dev/zero of=$DEV bs=1048576 count=1 conv=fsync 2>/dev/null || fail "cannot write $DEV"
{ unpack || echo bad > "$W/bad.bin"; } | { dd of=/dev/null bs=1024 count=1024 2>/dev/null; dd of=$DEV bs=1048576 seek=1 conv=fsync 2>/dev/null; } || fail "writing failed"
[ ! -f "$W/bad.bin" ] || fail "$ZIP is damaged: get it again"
sync
if [ -n "$VERIFY" ]; then
    echo "reading back ..."
    blockdev --flushbufs $DEV; echo 3 > /proc/sys/vm/drop_caches 2>/dev/null
    GOT=$({ cat "$W/head.bin"; dd if=$DEV bs=1048576 skip=1 count=$((MB - 1)) 2>/dev/null; } | sha256sum | cut -d' ' -f1)
    if [ -n "$SHA" ]; then
        [ "$GOT" = "$SHA" ] || fail "the eMMC does not hold the image of the .sha256 file: damaged download or a write error. Run again."
        echo "checked: the eMMC holds the image (SHA256 $GOT)"
    else echo "SHA256 of what the eMMC holds: $GOT"; fi
fi

# the partition table for this eMMC: backup GPT at its end, userdata up to the end (1 MiB aligned), new GUIDs
T="$W/gpt.bin"; cp "$W/head.bin" "$T"
LAST=$((DEVSECT - 1)); USABLE=$((LAST - 33)); END=$(((USABLE + 1) / 2048 * 2048 - 1))
guid() { g=$(dd if=/dev/urandom bs=16 count=1 2>/dev/null | od -An -tx1 | tr -d ' \n'); hex "${g%"${g#??????????????}"}4$(echo "$g" | cut -c16)8$(echo "$g" | cut -c18-32)"; }
guid | put "$T" 568
i=0; while [ $i -lt 9 ]; do guid | put "$T" $((1024 + i * 128 + 16)); i=$((i + 1)); done
le $END 8 | put "$T" $((1024 + 8 * 128 + 40))
le $USABLE 8 | put "$T" 560
le $LAST 8 | put "$T" 544
C=$(part "$T" 512 2 32 | crc); le $((0x$(echo $C | cut -c1-4))) 2 | put "$T" 602; le $((0x$(echo $C | cut -c5-8))) 2 | put "$T" 600
hcrc() {   # <file> <offset of the header>: CRC of its 92 bytes
    le 0 4 | put "$1" $(($2 + 16)); C=$(part "$1" 1 $2 92 | crc)
    le $((0x$(echo $C | cut -c1-4))) 2 | put "$1" $(($2 + 18)); le $((0x$(echo $C | cut -c5-8))) 2 | put "$1" $(($2 + 16))
}
hcrc "$T" 512
A="$W/alt.bin"; part "$T" 512 2 32 > "$A"; part "$T" 512 1 1 >> "$A"      # backup: entries, then the header
le $LAST 8 | put "$A" $((16384 + 24)); le 1 8 | put "$A" $((16384 + 32)); le $((LAST - 32)) 8 | put "$A" $((16384 + 72))
hcrc "$A" 16384
# the image's own backup GPT, now inside userdata, then the two new ones, the primary one last
dd if=/dev/zero of=$DEV bs=1048576 seek=$((MB - 1)) count=1 conv=notrunc 2>/dev/null &&
    dd if="$A" of=$DEV bs=512 seek=$((LAST - 32)) conv=notrunc,fsync 2>/dev/null &&
    dd if="$T" of=$DEV bs=1048576 conv=notrunc,fsync 2>/dev/null || fail "cannot write the partition table"
sync
# pl.scr of the released images: "load mmc 1:" -> "load mmc 0:" (same length), then the two CRCs of the U-Boot image
# header (64 bytes, big endian: header CRC at 4 with that field zero, data CRC at 24)
# (the FAT partition at 1 MiB, through a loop device: works before the system knows the new partitions)
[ "$(num "$T" 1056)" = 2048 ] || fail "partition 1 is not at 1 MiB"
L=$(losetup -f) && losetup -o 1048576 $L $DEV || { L=; fail "no loop device for the boot partition"; }
mkdir "$W/fat" && mount -t vfat $L "$W/fat" || fail "cannot mount the boot partition"
F="$W/fat/pl.scr"
if [ -f "$F" ] && grep -q 'load mmc 1:' "$F"; then
    sed 's/load mmc 1:/load mmc 0:/' "$F" > "$W/scr.bin"
    [ "$(wc -c < "$W/scr.bin")" = "$(wc -c < "$F")" ] || fail "pl.scr changed its size"
    hex "$(tail -c +65 "$W/scr.bin" | crc)" | put "$W/scr.bin" 24
    hex 00000000 | put "$W/scr.bin" 4
    hex "$(part "$W/scr.bin" 64 0 1 | crc)" | put "$W/scr.bin" 4
    cat "$W/scr.bin" > "$F" && sync && cmp "$W/scr.bin" "$F" || fail "cannot write pl.scr"
    echo "pl.scr: PL design from the eMMC"
fi
umount "$W/fat"; losetup -d $L 2>/dev/null; L=     # (Android's umount releases it already)
sync
blockdev --rereadpt $DEV 2>/dev/null     # not needed when the board is powered off next
echo
echo "$DEV: 9 partitions, userdata $(((END + 1 - $(num "$T" $((1024 + 8 * 128 + 32)))) / 2048)) MiB"
echo "Done. Power off, take the SD card out, power on: Android starts from the eMMC (the first start takes some minutes)."
