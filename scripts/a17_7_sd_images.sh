#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# After a17_6_build.sh <target> (+ a17_5_bootfw.sh <target> for BOOT.BIN), make what goes on an SD card, in one step:
#   out_amd_<target>/deploy/   boot.img, vendor_boot.img, super.img (sparse, slots a and b filled), BOOT.BIN, SHA256SUMS,
#                              BUILD_INFO; every writer puts boot/vendor_boot into both slots too (a and b the same)
#                              + update a card that already has the A16 layout, only the partitions asked for:
#                              a17_sd_update.sh (Linux card reader), update_sd_windows.cmd + a17_sd_update.ps1
#                              (Windows card reader), a17_fastboot_flash.sh/.cmd + zcu104_flash.uuu (card in the
#                              board, U-Boot fastboot over USB); a17_sd_install.sh: the old dual-boot card
#   out_amd_<target>/sdcard/   the SD-card package for anyone: <target>_a17_sd.img.zip + .sha256, README.md,
#                              write_sd_windows.cmd + a17_sd_write.ps1 (Windows), a17_sd_write.sh (Linux)
#                              -> share this folder; a17_sd_image.sh makes it (SD_IMAGE=0 skips it)
# Card already written once and in this machine's reader: a17_7_sd_update.sh <target> instead (deploy/ + card update).
# BOOT.BIN: vendor/amd/<board>/bootfw/<target>/BOOT.BIN if a target has its own (e.g. with a bitstream), else
# the board's generic vendor/amd/<board>/bootfw/BOOT.BIN (a17_5_bootfw.sh).
# Usage: device/amd/scripts/a17_7_sd_images.sh [target, default zcu104]   (env: AOSP, default the tree this script
#        is in)
#        SUPER_SLOTS=a   super.img with slot a only (default ab): the card .zip is half the size, for downloads (a GitHub
#                        release file must be below 2 GiB); slot b stays empty until an update or the flash script fills it
# The images are read from out_amd_<target>/target/product/<device> (a17_6_build.sh; checked against its
# previous_build_config.mk). Output on the terminal and in out_amd_<target>/a17_sd_images.log.

set -e
SRC=$(cd $(dirname $0); pwd)
PRODUCT=${1:-zcu104}
AOSP=${AOSP:-$(cd $SRC/../../..; pwd)}
DEVICE=zcu104
case $PRODUCT in kv260*) DEVICE=kv260 ;; esac
T=$AOSP/out_amd_$PRODUCT
P=$T/target/product/$DEVICE
# boot firmware: a target's own (e.g. with a bitstream) if built, else the board's generic one
BOOTBIN=${BOOTBIN:-$AOSP/vendor/amd/$DEVICE/bootfw/$PRODUCT/BOOT.BIN}
[ -f $BOOTBIN ] || BOOTBIN=$AOSP/vendor/amd/$DEVICE/bootfw/BOOT.BIN
O=$T/deploy
# everything from here on: terminal + out_amd_<target>/a17_sd_images.log
mkdir -p $T
exec > >(tee $T/a17_sd_images.log) 2>&1
trap 'echo "SD_IMAGES_RC=1 (failed at line $LINENO)"' ERR
echo "== SD images for $PRODUCT, start $(date)"

grep -q "^PREVIOUS_BUILD_CONFIG := $PRODUCT-" $P/previous_build_config.mk 2>/dev/null ||
    { echo "$P is not a $PRODUCT build ($(cat $P/previous_build_config.mk 2>/dev/null)): a17_6_build.sh $PRODUCT first"; exit 1; }
for f in boot.img vendor_boot.img super.img; do [ -f $P/$f ] || { echo "missing $P/$f: a17_6_build.sh $PRODUCT first"; exit 1; }; done
[ -f $BOOTBIN ] || { echo "missing $BOOTBIN (a17_5_bootfw.sh $PRODUCT)"; exit 1; }
rm -rf $O; mkdir -p $O
cp -f $P/boot.img $P/vendor_boot.img $BOOTBIN $O/
# KV260 PL design (2026-12-17, kv260_pl.conf): pl.bin + pl.scr from a17_5_bootfw.sh for the card's FAT partition (the
# QSPI U-Boot loads the bitstream from there); none for a CPU-only build
PLF=
if [ -d $AOSP/vendor/amd/$DEVICE/bootfw/pl ]; then
    cp -f $AOSP/vendor/amd/$DEVICE/bootfw/pl/pl.bin $AOSP/vendor/amd/$DEVICE/bootfw/pl/pl.scr $O/
    PLF="pl.bin pl.scr"
    echo "PL design files: $PLF ($(grep -m1 '^#' $AOSP/vendor/amd/$DEVICE/bootfw/pl/pl.cmd))"
fi
# super.img with BOTH slots filled (system_a and system_b, ... the same images): the build's super.img has only
# slot a (its _b partitions are empty, for an OTA to fill), so a board falling back to slot b had nothing to boot.
# Same lpmake arguments as the build (build_super_image.py), only with _b sized and imaged like _a. Sparse
# (~2 GB instead of 8 GB): a17_sd_install.sh, a17_sd_image.sh and a17_sd_update.sh/.ps1 write sparse images themselves.
mi() { sed -n "s/^$1=//p" $P/misc_info.txt; }
imgsize() {   # unpacked size: Android sparse image -> blocks * block size, else the file size
    if [ "$(od -An -tx4 -N4 $1 | tr -d ' ')" = ed26ff3a ]; then
        echo $(( $(od -An -tu4 -j12 -N4 $1) * $(od -An -tu4 -j16 -N4 $1) ))
    else stat -c %s $1; fi
}
if [ "${SUPER_SLOTS:-ab}" = ab ] && [ "$(mi ab_update)" = true ] && [ "$(mi dynamic_partition_retrofit)" != true ] && [ "$(mi super_block_devices)" = super ]; then
    LPARGS="--metadata-size 65536 --super-name super --metadata-slots 3 --device super:$(mi super_super_device_size)"
    [ "$(mi virtual_ab)" = true ] && [ "$(mi virtual_ab_retrofit)" != true ] && LPARGS="$LPARGS --virtual-ab"
    for g in $(mi super_partition_groups); do
        LPARGS="$LPARGS --group ${g}_a:$(mi super_${g}_group_size) --group ${g}_b:$(mi super_${g}_group_size)"
        for p in $(mi super_${g}_partition_list); do
            [ -f $P/$p.img ] || { echo "missing $P/$p.img (for super.img)"; exit 1; }
            for s in a b; do
                LPARGS="$LPARGS --partition ${p}_$s:readonly:$(imgsize $P/$p.img):${g}_$s --image ${p}_$s=$P/$p.img"
            done
        done
    done
    $T/host/linux-x86/bin/lpmake $LPARGS --sparse --output $O/super.img > $T/a17_lpmake.log 2>&1 ||
        { cat $T/a17_lpmake.log; echo "lpmake failed (super.img with both slots)"; exit 1; }
    echo "super.img: slots a and b filled ($(stat -c %s $O/super.img) bytes sparse)"
else
    echo "SUPER_SLOTS=${SUPER_SLOTS:-ab}, A/B $(mi ab_update), retrofit $(mi dynamic_partition_retrofit): build's super.img as is (slot a)"
    cp -f $P/super.img $O/super.img
fi
cp -f $SRC/a17_sd_install.sh $O/
# updates over USB without moving the card (U-Boot fastboot): Linux script, Windows .cmd (CRLF), NXP uuu list
cp -f $SRC/fastboot/a17_fastboot_flash.sh $SRC/fastboot/zcu104_flash.uuu $O/
chmod +x $O/a17_fastboot_flash.sh
sed 's/\r*$/\r/' $SRC/fastboot/a17_fastboot_flash.cmd > $O/a17_fastboot_flash.cmd
# updates with the card in a reader: only the partitions asked for (Linux; Windows files with CRLF)
cp -f $SRC/sdcard/a17_sd_update.sh $O/; chmod +x $O/a17_sd_update.sh
for f in update_sd_windows.cmd a17_sd_update.ps1; do sed 's/\r*$/\r/' $SRC/sdcard/$f > $O/$f; done
( cd $O && sha256sum boot.img vendor_boot.img super.img BOOT.BIN $PLF > SHA256SUMS )
{
    echo "PRODUCT=$PRODUCT"
    echo "FINGERPRINT=$(cat $P/build_fingerprint-$PRODUCT.txt 2>/dev/null || cat $P/build_fingerprint.txt)"
    echo "DATE=$(date -r $P/super.img '+%Y-%m-%d %H:%M %Z')"
    echo "BOOTBIN=$BOOTBIN"
    [ -z "$PLF" ] || echo "PL=$(sed -n 's/^# \([^ ]*\) .*/\1/p;q' $AOSP/vendor/amd/$DEVICE/bootfw/pl/pl.cmd)"
    echo "CONFIG_REV=$(git -C $SRC describe --always --dirty 2>/dev/null || echo unknown)"
} > $O/BUILD_INFO
cat $O/BUILD_INFO
ls -la $O
if [ "${SD_IMAGE:-1}" = 1 ]; then bash $SRC/a17_sd_image.sh $O $T/sdcard; fi
echo "== done $(date)"
echo SD_IMAGES_RC=0
