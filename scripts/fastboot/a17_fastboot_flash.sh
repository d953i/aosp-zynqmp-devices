#!/bin/sh
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Flash an AOSP 17 ZCU104 build with fastboot (U-Boot's fastboot). Android lives on the SD card or on the board's M.2
# SATA SSD (since 2026-12-10, both kept): U-Boot boots the disk named in android.env on the SD card's FAT partition
# (android_media=sd|ssd; no file/empty = auto: the SSD if it has the Android partitions, else the SD card) and
# fastboot flashes that disk by GPT name (bootfw/u-boot-patches/0001, 0003). BOOT.BIN always stays on the SD card
# (the ZynqMP boot ROM cannot boot from SATA). The flash list follows the i.MX8 uuu lists (boot images, super, misc
# cleared so U-Boot starts at slot a); both slots get the same images.
#
# Examples:  a17_fastboot_flash.sh -u <ip> -m ssd -g     new SSD: partition table, images, boot from the SSD
#            a17_fastboot_flash.sh -u <ip> -m sd         images to the SD card (written with the SD image before)
#            a17_fastboot_flash.sh -u <ip> -m sd -S      only switch the board to the SD card's Android, flash nothing
#
# Board side: an SD card that boots U-Boot, and U-Boot in fastboot mode over Ethernet (the ZCU104 and KV260 USB
# ports are host only, so fastboot over USB cannot work there):
#     - from Android:          adb reboot bootloader, or on the serial console: su 0 reboot bootloader
#                              (U-Boot takes a DHCP address, prints "fastboot -s udp:<ip>" and waits)
#     - from the U-Boot prompt: scsi scan; setenv autoload no; dhcp; fastboot udp
#       (scsi scan finds the SSD, the boot command normally does it; without it fastboot answers "no such device")
# PC side: fastboot from Android platform-tools (or the AOSP build's out/host/linux-x86/bin) in PATH.
#
# Usage: a17_fastboot_flash.sh [-m sd|ssd|auto] [-S] [-g] [-w] [-n] [-u <board ip>] [image dir]
#   image dir: boot.img, vendor_boot.img, super.img, BOOT.BIN (default: this script's folder)
#   -m  where Android lives: sd (SD card), ssd (M.2 SSD) or auto; written to android.env on the SD card, the board
#       boots from there from now on. Without -m: the disk U-Boot chose at this boot (android.env or auto)
#   -S  only select the disk (-m) and reboot; no images are written
#   -g  first create the Android partition table on the SSD (ERASES THE WHOLE SSD; new or foreign SSD); implies -w
#       and -m ssd. An SD card gets its layout from the SD image (a17_7_sd_images.sh), not from here
#   -w  also wipe userdata and metadata (factory reset; first boot formats them again)
#   -n  do not write BOOT.BIN (boot firmware on the SD card's FAT partition)
#   -k  kernel only: boot, vendor_boot (kernel, dtb, vendor ramdisk with the VCU firmware) and BOOT.BIN, no super.img
#       (~1 min instead of ~20: U-Boot's fastboot UDP does ~2.5 MB/s). Only when the Android partitions in super are
#       unchanged since the last full flash (the kernel is monolithic: no modules in super)
#   -u  fastboot over Ethernet (UDP) to the board's U-Boot at <board ip> (needed on the ZCU104/KV260). Not TCP: U-Boot's
#       legacy TCP (fastboot tcp) offers a 2920-byte window and stalled with "rx inactivity timeout" (2026-12-14)
# Afterwards the board reboots into Android slot a.

set -e
WIPE=0; BOOTFW=1; NET=; GPT=0; MEDIA=; SELECT_ONLY=0; KERNEL_ONLY=0
#while getopts wnu: o; do case $o in w) WIPE=1 ;; n) BOOTFW=0 ;; u) NET=$OPTARG ;; *) sed -n '2,24p' $0; exit 1 ;; esac; done
#while getopts gwnu: o; do case $o in g) GPT=1; WIPE=1 ;; w) WIPE=1 ;; n) BOOTFW=0 ;; u) NET=$OPTARG ;; *) sed -n '2,20p' $0; exit 1 ;; esac; done
#while getopts m:Sgwnu: o; do case $o in m) MEDIA=$OPTARG ;; S) SELECT_ONLY=1 ;; g) GPT=1; WIPE=1 ;; w) WIPE=1 ;; n) BOOTFW=0 ;; u) NET=$OPTARG ;; *) sed -n '2,32p' $0; exit 1 ;; esac; done
while getopts m:Sgwnku: o; do case $o in m) MEDIA=$OPTARG ;; S) SELECT_ONLY=1 ;; g) GPT=1; WIPE=1 ;; w) WIPE=1 ;; n) BOOTFW=0 ;; k) KERNEL_ONLY=1 ;; u) NET=$OPTARG ;; *) sed -n '2,36p' $0; exit 1 ;; esac; done
shift $((OPTIND - 1))
if [ $KERNEL_ONLY = 1 ] && { [ $GPT = 1 ] || [ $WIPE = 1 ]; }; then
    echo "-k (kernel only) cannot be combined with -g/-w: they need the full images"; exit 1
fi
case "$MEDIA" in ""|sd|ssd|auto) ;; *) echo "-m: sd, ssd or auto"; exit 1 ;; esac
if [ $GPT = 1 ]; then
    [ "$MEDIA" != sd ] && [ "$MEDIA" != auto ] || { echo "-g creates the SSD's partition table: use -m ssd (the SD card's comes from the SD image)"; exit 1; }
    MEDIA=ssd
fi
[ $SELECT_ONLY = 0 ] || [ -n "$MEDIA" ] || { echo "-S needs -m sd|ssd|auto"; exit 1; }
D=${1:-$(cd $(dirname $0); pwd)}
FB=${FASTBOOT:-fastboot}
command -v $FB > /dev/null || { echo "fastboot not found (Android platform-tools, or set FASTBOOT=<path>)"; exit 1; }
[ -z "$NET" ] || FB="$FB -s udp:$NET"
if [ $SELECT_ONLY = 0 ]; then
#for f in boot.img vendor_boot.img super.img; do [ -f $D/$f ] || { echo "missing $D/$f"; exit 1; }; done
IMGS="boot.img vendor_boot.img super.img"; [ $KERNEL_ONLY = 0 ] || IMGS="boot.img vendor_boot.img"
for f in $IMGS; do [ -f $D/$f ] || { echo "missing $D/$f"; exit 1; }; done
[ $BOOTFW = 0 ] || [ -f $D/BOOT.BIN ] || { echo "missing $D/BOOT.BIN (or use -n)"; exit 1; }
if [ -f $D/SHA256SUMS ]; then (cd $D && sha256sum --quiet -c SHA256SUMS) || { echo "SHA256SUMS mismatch in $D"; exit 1; }; fi
[ -f $D/BUILD_INFO ] && cat $D/BUILD_INFO
fi

if [ -n "$NET" ]; then
    # network devices are not listed by "fastboot devices": ask the board itself
    echo "Waiting for the board's U-Boot fastboot at udp:$NET (adb reboot bootloader, or 'dhcp; fastboot udp' in U-Boot)..."
    until $FB getvar product > /dev/null 2>&1; do sleep 2; done
    $FB getvar product
else
    echo "Waiting for the board in fastboot mode (adb reboot bootloader, or 'fastboot usb 0' in U-Boot)..."
    until $FB devices 2>/dev/null | grep -q fastboot; do sleep 1; done
    $FB devices
fi

# KV260 (2026-12-17; Kria U-Boot sets card1_name from the carrier EEPROM): Android on the SD card only (mmc 1, the
# boot command already pointed fastboot at it), boot firmware in QSPI (a17_5_bootfw.sh kv260; mmc 0 is the production
# SOM's eMMC, not a FAT partition): no BOOT.BIN, no disk choice, no SSD
if $FB oem 'run:test x${card1_name} = xSCK-KV-G' > /dev/null 2>&1; then
    echo "KV260: Android on the disk U-Boot chose (SD card, or the eMMC without a card); BOOT.BIN not written (QSPI boot firmware, a17_5_bootfw.sh kv260)"
    [ -z "$MEDIA" ] && [ $GPT = 0 ] || { echo "-m/-g/-S are for the ZCU104 (SD card or SSD), not the KV260"; exit 1; }
    BOOTFW=0
fi

IF="the disk U-Boot chose"
if [ -n "$MEDIA" ]; then
    # the choice for all later boots: android.env on the SD card's FAT partition (the boot command imports it)
    E=$(mktemp)
    if [ $MEDIA = auto ]; then printf 'android_media=\n' > $E; else printf 'android_media=%s\n' $MEDIA > $E; fi
    $FB stage $E
    $FB oem 'run:fatwrite mmc 0:1 0x10000000 android.env ${filesize}'
    rm -f $E
    # this fastboot session flashes the chosen disk (auto as at boot: the SSD if it has a misc partition)
    case $MEDIA in
        sd)   IF=mmc ;;
        ssd)  IF=scsi ;;
        auto) if $FB oem 'run:part number scsi 0 misc bpn' > /dev/null 2>&1; then IF=scsi; else IF=mmc; fi ;;
    esac
    $FB oem "run:setenv fastboot_blk_iface $IF"
    $FB oem 'run:setenv fastboot_blk_dev 0'
    echo "Android media: $MEDIA ($IF 0)"
    if [ $SELECT_ONLY = 1 ]; then
        $FB reboot
        echo "Selected $MEDIA; the board boots Android from $IF 0."
        exit 0
    fi
fi

if [ $GPT = 1 ]; then
    # Android partition table on the SSD (scsi 0), same names and sizes as the SD card layout had (no FAT 'boot':
    # BOOT.BIN stays on the SD card); userdata takes the rest. U-Boot generates the UUIDs (CONFIG_RANDOM_UUID).
    echo "Creating the Android partition table on the SSD (everything on it is erased)..."
    # Off (2026-12-10): a fastboot command is at most 64 bytes, U-Boot got the list cut off ("Partition list incomplete")
    #$FB oem 'run:gpt write scsi 0 "name=misc,start=1M,size=1M;name=boot_a,size=64M;name=boot_b,size=64M;name=vendor_boot_a,size=32M;name=vendor_boot_b,size=32M;name=metadata,size=16M;name=super,size=8G;name=userdata,size=-"'
    # the list is assembled in U-Boot variable p, one partition per command (each command < 64 bytes)
    $FB oem 'run:setenv p'
    for e in name=misc,start=1M,size=1M name=boot_a,size=64M name=boot_b,size=64M name=vendor_boot_a,size=32M \
             name=vendor_boot_b,size=32M name=metadata,size=16M name=super,size=8G name=userdata,size=-; do
        $FB oem "run:setenv p \"\${p}$e;\""
    done
    $FB oem "run:gpt write $IF 0 \"\$p\""
    # U-Boot keeps the partition table type it found at its SSD scan (an old MBR stays "DOS"): the new partitions
    # are only seen after a restart; with nothing bootable on the SSD it comes back to fastboot by itself
    echo "Restarting U-Boot to read the new partition table..."
    $FB reboot
    sleep 15
    until $FB getvar product > /dev/null 2>&1; do sleep 2; done
fi
#for p in boot_a boot_b vendor_boot_a vendor_boot_b super misc; do
#    $FB getvar partition-size:$p 2>&1 | grep -q "partition-size:$p: 0x" || { echo "no partition '$p' on the card: not an AOSP 17 ZCU104 card (write the SD image first)"; exit 1; }
#done
#for p in boot_a boot_b vendor_boot_a vendor_boot_b super misc metadata userdata; do
#    $FB getvar partition-size:$p 2>&1 | grep -q "partition-size:$p: 0x" || { echo "no partition '$p' on the SSD: create the partition table first (-g, erases the SSD)"; exit 1; }
#done
for p in boot_a boot_b vendor_boot_a vendor_boot_b super misc metadata userdata; do
    $FB getvar partition-size:$p 2>&1 | grep -q "partition-size:$p: 0x" || { echo "no partition '$p' on $IF: SSD -> -m ssd -g (erases the SSD), SD card -> write the SD image"; exit 1; }
done

# both slots the same: super.img holds slot a's and slot b's logical partitions (a17_7_sd_images.sh), so U-Boot can
# fall back to b
for s in a b; do
    $FB flash boot_$s $D/boot.img
    $FB flash vendor_boot_$s $D/vendor_boot.img
done
#$FB flash super $D/super.img
if [ $KERNEL_ONLY = 1 ]; then echo "kernel only (-k): super left as it is"; else $FB flash super $D/super.img; fi
if [ $BOOTFW = 1 ]; then
    # fastboot download goes to U-Boot's fastboot buffer (CONFIG_FASTBOOT_BUF_ADDR 0x10000000); U-Boot sets ${filesize}
    $FB stage $D/BOOT.BIN
    $FB oem 'run:fatwrite mmc 0:1 0x10000000 BOOT.BIN ${filesize}'
fi
# A/B: U-Boot rebuilds the control block in misc (slot a first) when it is empty; set_active is a no-op in U-Boot
# Off (2026-12-10): U-Boot's block backend cannot erase on the SSD ("failed to erase partition"): zeros instead
#$FB erase misc
M=$(mktemp); dd if=/dev/zero of=$M bs=1M count=1 2> /dev/null
$FB flash misc $M
rm -f $M
if [ $WIPE = 1 ]; then
    # zeros over the start only: on the SSD U-Boot "erases" by writing zeros (no erase op), ~110 GB of userdata would
    # take hours; a cleared superblock is enough, Android formats both on the next boot
    #$FB erase metadata
    #$FB erase userdata
    Z=$(mktemp); dd if=/dev/zero of=$Z bs=1M count=16 2> /dev/null
    $FB flash metadata $Z
    $FB flash userdata $Z
    rm -f $Z
fi
$FB reboot
echo "Flashed $D to $IF; the board boots Android slot a."
