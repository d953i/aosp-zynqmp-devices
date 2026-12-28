#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Boot firmware for an AMD AOSP 17 target: BOOT.BIN = FSBL + PMU firmware + (PL bitstream) + TF-A + U-Boot DTB +
# U-Boot.
#   Board (from the target): zcu104* -> device/amd/bootfw/zcu104/board.sh (SD card BOOT.BIN, optional PL design),
#                            kv260*  -> device/amd/bootfw/kv260/board.sh (QSPI BOOT.BIN; optional PL design as files
#                            for the SD card)
#   PL configuration (2nd argument, optional): the board's PL design, "none" = no bitstream; without it the board's
#   default (ZCU104_PL in scripts/zcu104_pl.conf, KV260_PL in scripts/kv260_pl.conf). It must match the kernel's (a17_4_kernel.sh).
# Common here: sources from the tree (manifest, tag xilinx_v2026.2: vendor/amd/bootloader/{embeddedsw,
# arm-trusted-firmware,u-boot-xlnx}) copied to out_amd_<target>/bootfw and built there (the tree stays clean), our
# U-Boot patches (device/amd/bootfw/u-boot-patches) and device/amd/bootfw/uboot_android.config (bootstd Android
# bootmeth, A/B, fastboot over Ethernet), PMU firmware (+ device DNA readable), TF-A, U-Boot, bootgen; toolchains +
# bootgen of Vitis 2025.2 (Vivado is not needed). The board file adds FSBL, psu_init, PL, U-Boot defconfig/fragments,
# TF-A console and the U-Boot DTB (the kernel's, from a17_4_kernel.sh <target>; the FSBL loads it to 0x100000).
# Result: vendor/amd/<board>/bootfw/BOOT.BIN (what a17_7_sd_images.sh / the flash scripts take); parts in
# out_amd_<target>/bootfw. All output on the terminal and in out_amd_<target>/a17_bootfw.log (BOOTFW_RC=<rc>).
# Usage: device/amd/scripts/a17_5_bootfw.sh [target, default zcu104] [PL configuration]
#   e.g. a17_5_bootfw.sh zcu104   a17_5_bootfw.sh zcu104 zcu104_trd   a17_5_bootfw.sh zcu104 none   a17_5_bootfw.sh kv260
#   (env: AOSP, default the tree this script is in; ToolsPath, default /tools/2025.2/Vitis; XSA, ZCU104_PL_BIT:
#   device/amd/bootfw/zcu104/board.sh; KV260_SOM, KV260_PL_XSA, KV260_PL_BIT: device/amd/bootfw/kv260/board.sh)

set -e
SRC=$(cd $(dirname $0); pwd)
TOP=$(cd $SRC/..; pwd)
TARGET=${1:-zcu104}
PL_ARG=${2:-}
case $TARGET in zcu104*) BOARD=zcu104 ;; kv260*) BOARD=kv260 ;; *) echo "unknown target $TARGET (zcu104*, kv260*)"; exit 1 ;; esac
# only Vitis is needed (its gnu toolchains and bootgen)
ToolsPath=${ToolsPath:-/tools/2025.2/Vitis}
AOSP=${AOSP:-$(cd $TOP/../..; pwd)}
BL=$AOSP/vendor/amd/bootloader
T=$AOSP/out_amd_$TARGET
KOUT=$T/kernel
Release=2026.2
B=$T/bootfw
I=$B/images
DEST=$AOSP/vendor/amd/$BOARD/bootfw
. $TOP/bootfw/$BOARD/board.sh
# sets PL, DTB, Version, PMUFW_CFLAGS, TFA_CONSOLE, UBOOT_DEFCONFIG, UBOOT_FRAGMENTS, UBOOT_ON/OFF, MAX_BOOTBIN
board_config
[ ${#Version} -le 40 ] || { echo "Version '$Version' is ${#Version} bytes: the boot header UDF allows 40"; exit 1; }

# everything from here on: terminal + log
mkdir -p $T
exec > >(tee $T/a17_bootfw.log) 2>&1
trap 'echo "BOOTFW_RC=1 (failed at line $LINENO)"' ERR
echo "== boot firmware for $TARGET (board $BOARD), PL configuration '${PL:-none}', start $(date)"

source $ToolsPath/settings64.sh > /dev/null
for t in mb-gcc aarch64-none-elf-gcc aarch64-linux-gnu-gcc bootgen xxd unzip fdtput fdtget; do
    which $t > /dev/null || { echo "$t not in PATH ($ToolsPath/settings64.sh)"; exit 1; }
done
for r in embeddedsw arm-trusted-firmware u-boot-xlnx; do
    [ -n "$(ls -A $BL/$r 2>/dev/null)" ] || { echo "$BL/$r missing: repo sync first"; exit 1; }
done
[ -f $KOUT/arch/arm64/boot/dts/xilinx/$DTB ] || { echo "run a17_4_kernel.sh $TARGET first (no $DTB in $KOUT)"; exit 1; }

rm -rf $B
mkdir -p $I
touch $T/.out-dir   # Soong's marker for an out dir: its file finder skips it
copy_src() {   # <tree dir> <build dir>: without the repo .git link (its relative paths do not work in a copy)
    mkdir -p $2 && tar -C $1 --exclude=.git -cf - . | tar -C $2 -xf -
}
copy_src $BL/embeddedsw $B/embeddedsw
copy_src $BL/arm-trusted-firmware $B/arm-trusted-firmware
copy_src $BL/u-boot-xlnx $B/u-boot
# our U-Boot patches (on the copy): 0001 fastboot block backend, 0002 bootmeth_android on any block device (mainline:
# MMC only), 0003 fastboot disk from the environment, 0004 serial number from the board EEPROM or the device DNA,
# 0005 display driver without a monitor, 0006 logo in the middle, 0007 the logo on the PL compositor (only with their options)
for p in $TOP/bootfw/u-boot-patches/*.patch; do
    [ -f "$p" ] || continue
    echo "U-Boot patch: $(basename $p)"
    patch -d $B/u-boot -p1 -s --no-backup-if-mismatch < $p || { echo "U-Boot patch failed: $p"; exit 1; }
done
# U-Boot's version string normally takes the git hash; the copy has no .git, so name the source tag instead
echo "-xilinx_v$Release" > $B/u-boot/.scmversion

# the board's XSA / bitstream (sets BIT, empty = no PL)
board_prepare
# PL info for Android (2026-12-16): U-Boot adds androidboot.amd_pl=<design>,<date>,<time> to the kernel command line
# (ro.boot.amd_pl; the PlInfo app puts it into the device name in Settings > About). Date and time of the .bit header
# (fields c and d: when Vivado wrote the bitstream); "generic" without a bitstream. It travels in BOOT.BIN with the
# bitstream, so it is right after kernel- or system-only flashes too.
# bit_info <.bit>: "<date>,<time>" of its header (the KV260's pl.scr needs it too)
bit_info() {
    python3 - "$1" <<'EOF'
import struct, sys
d = open(sys.argv[1], 'rb').read(512)
f, i = {}, 13   # 13-byte preamble, then fields: key byte, 16-bit length, value (key 'e' = bitstream length)
while i + 3 <= len(d) and chr(d[i]) in 'abcd':
    n = struct.unpack('>H', d[i + 1:i + 3])[0]
    f[chr(d[i])] = d[i + 3:i + 3 + n].rstrip(b'\0').decode('ascii', 'replace')
    i += 3 + n
date = f.get('c', '').replace('/', '-') or 'nodate'
print(date + ',' + (f.get('d', '')[:5] or 'notime'))
EOF
}
AMD_PL=generic
if [ -n "$BIT" ]; then
    PLTAG=${PL#${BOARD}_}
    AMD_PL=$PLTAG,$(bit_info "$BIT")
fi
echo "PL info for Android: androidboot.amd_pl=$AMD_PL"

echo "Building PMU firmware..."
cd $B/embeddedsw/lib/sw_apps/zynqmp_pmufw/src
# The device DNA (PS eFUSE 0xFFCC100C-0xFFCC1014) readable for the APU/RPUs, read-only, like EFUSE_IPDISABLE (0xFFCC1018)
# right after it: U-Boot uses it as the serial number of a board without an ID EEPROM (u-boot-patches/0004)
sed -i 's|^\([[:space:]]*\)\.startAddr = EFUSE_IPDISABLE,|\1.startAddr = EFUSE_BASEADDR + 0x0000100CU, /* DNA_0 */|' pm_mmio_access.c
grep -q 'startAddr = EFUSE_BASEADDR + 0x0000100CU' pm_mmio_access.c || { echo "PMUFW: device DNA not opened for reading"; exit 1; }
# (2026-12-23) optional: the board's own changes to the PMU firmware (in this folder of the build copy)
if declare -F board_pmufw > /dev/null; then board_pmufw; fi
make CFLAGS="$PMUFW_CFLAGS"
cp executable.elf $I/pmufw.elf

echo "Building FSBL..."
board_fsbl

# TF-A: the board's console UART, U-Boot at 0x8000000
echo "Building TF-A..."
cd $B/arm-trusted-firmware
make -j$(nproc) CROSS_COMPILE=aarch64-none-elf- PLAT=zynqmp RESET_TO_BL31=1 ZYNQMP_CONSOLE=$TFA_CONSOLE \
    PRELOADED_BL33_BASE=0x8000000 bl31
cp build/zynqmp/release/bl31/bl31.elf $I/bl31.elf

echo "Building U-Boot..."
cd $B/u-boot
board_uboot_env
make ARCH=arm CROSS_COMPILE=aarch64-linux-gnu- $UBOOT_DEFCONFIG
board_uboot_config
scripts/kconfig/merge_config.sh -m .config $TOP/bootfw/uboot_android.config $UBOOT_FRAGMENTS
# the PL info (AMD_PL above) on the kernel command line, next to androidboot.boot_part_uuid
if grep -q 'androidboot.amd_pl=${amd_pl}' .config; then
    # a boot command that takes it from ${amd_pl} (KV260: its default here, pl.scr from the SD card sets the loaded
    # design's)
    sed -i "s|setenv amd_pl generic;|setenv amd_pl $AMD_PL;|" .config
    grep -q "setenv amd_pl $AMD_PL;" .config || { echo "U-Boot: setenv amd_pl not in CONFIG_BOOTCOMMAND"; exit 1; }
else
sed -i "s|setenv bootargs androidboot.boot_part_uuid=\${bpu};|setenv bootargs androidboot.boot_part_uuid=\${bpu} androidboot.amd_pl=$AMD_PL;|" .config
grep -q "androidboot.amd_pl=$AMD_PL;" .config || { echo "U-Boot: androidboot.amd_pl not in CONFIG_BOOTCOMMAND"; exit 1; }
fi
make ARCH=arm CROSS_COMPILE=aarch64-linux-gnu- olddefconfig
for o in BOOTMETH_ANDROID CMD_ABOOTIMG ANDROID_BOOT_IMAGE ANDROID_AB UDP_FUNCTION_FASTBOOT FASTBOOT_FLASH_BLOCK \
         FASTBOOT_OEM_RUN FAT_WRITE $UBOOT_ON; do
    grep -q "^CONFIG_$o=y" .config || { echo "U-Boot: CONFIG_$o did not stick"; exit 1; }
done
for o in $UBOOT_OFF; do
    ! grep -q "^CONFIG_$o=y" .config || { echo "U-Boot: CONFIG_$o still on"; exit 1; }
done
board_uboot_check
make ARCH=arm CROSS_COMPILE=aarch64-linux-gnu- -j$(nproc)
cp u-boot.elf $I/u-boot.elf
cp -f $KOUT/arch/arm64/boot/dts/xilinx/$DTB $I/system.dtb
board_dtb_check

echo "Generating BOOT.BIN ($Version)..."
printf '%s' "$Version" | xxd -p -c 256 | awk '{ s = $0; while (length(s) < 80) s = s "0"; print s }' > $I/udf.txt
# a PL design: the FSBL loads the bitstream right after the PMU firmware (before TF-A/U-Boot/Linux touch the PL)
PL_LINE=
if [ -n "$BIT" ]; then cp -f $BIT $I/pl.bit; PL_LINE="[destination_device=pl] $I/pl.bit"; fi
cat > $I/boot.bif <<EOF
the_ROM_image:
{
	[udf_bh] $I/udf.txt
	[bootloader, destination_cpu=a53-0] $I/fsbl.elf
	[pmufw_image] $I/pmufw.elf
	$PL_LINE
	[destination_cpu=a53-0, exception_level=el-3, trustzone] $I/bl31.elf
	[destination_cpu=a53-0, load=0x00100000] $I/system.dtb
	[destination_cpu=a53-0, exception_level=el-2] $I/u-boot.elf
}
EOF
bootgen -arch zynqmp -image $I/boot.bif -o $I/BOOT.BIN -w
[ -z "$MAX_BOOTBIN" ] || [ $(stat -c %s $I/BOOT.BIN) -le $MAX_BOOTBIN ] || { echo "BOOT.BIN larger than $MAX_BOOTBIN bytes"; exit 1; }
mkdir -p $DEST
cp -f $I/BOOT.BIN $DEST/BOOT.BIN
ls -l $I $DEST/BOOT.BIN
strings $I/u-boot.elf | grep -m1 'U-Boot 20' || true
echo "Revision Info: $(dd if=$I/BOOT.BIN bs=1 skip=$((0x70)) count=40 status=none | tr -d '\0')"
board_done
echo "== done $(date)"
echo BOOTFW_RC=0
