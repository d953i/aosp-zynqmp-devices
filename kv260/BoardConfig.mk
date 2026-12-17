# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD Kria KV260 board configuration (AOSP 17 QPR2, Android common kernel android17-6.18).
# Boot: QSPI boot firmware (FSBL/PMU/TF-A/U-Boot in Image A or B, a17_5_bootfw.sh kv260) -> U-Boot's Android bootmeth
# loads boot_<slot> + vendor_boot_<slot> from the SD card (SD1, mmc 1; bootfw/kv260/uboot_android.config). Both KV260
# SOM device trees are in vendor_boot (production SOM with eMMC / starter-kit SOM): U-Boot picks one (adtb_idx).
# CPU only: no PL design (no bitstream); PS DisplayPort and the Mali-400 MP2 for the display.
#

include device/amd/common/BoardConfigCommon.mk
-include vendor/amd/kv260/BoardConfigVendor.mk

TARGET_BOOTLOADER_BOARD_NAME := kv260

# PS UART1 = the carrier's micro-USB UART (JTAG/UART connector J4)
BOARD_KERNEL_CMDLINE += console=ttyPS1,115200
# As the KV260 Ubuntu image: PL clocks stay on without a PL design that claims them
BOARD_KERNEL_CMDLINE += clk_ignore_unused

BOARD_BOOTCONFIG += androidboot.hardware=kv260
# SD card on the carrier = SD1 (mmcblk1 on the production SOM, whose eMMC is SD0 ff160000.mmc). U-Boot also passes
# androidboot.boot_part_uuid (the card's misc partition): init then takes its partitions only from that disk.
BOARD_BOOTCONFIG += androidboot.boot_devices=axi/ff170000.mmc
