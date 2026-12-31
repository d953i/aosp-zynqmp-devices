# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD ZCU104 board configuration (AOSP 17 QPR2, Android common kernel android17-6.18).
#

include device/amd/common/BoardConfigCommon.mk
-include vendor/amd/zcu104/BoardConfigVendor.mk

TARGET_BOOTLOADER_BOARD_NAME := zcu104

# PS UART0 = board USB-UART (FT4232H interface B)
BOARD_KERNEL_CMDLINE += console=ttyPS0,115200

# R5 cores (RPU) as remoteproc + rpmsg: the vendor.amd.hardware.rpu HAL's sepolicy and compatibility matrix
include device/amd/common/shared/rpu/BoardConfig.mk

# Board ID EEPROM: the vendor.amd.hardware.eeprom HAL's sepolicy and compatibility matrix
include device/amd/common/shared/eeprom/BoardConfig.mk

# adb over PS UART1: sepolicy
include device/amd/common/shared/adb_uart/BoardConfig.mk

# PL design of the build (ZCU104_PL, written by a17_4_kernel.sh): with the VCU, the Codec2 V4L2 service's sepolicy
-include vendor/amd/zcu104/kernel/pl.mk
# (zcu104_vcu and AMD's HDMI TRD zcu104_trd both have the VCU)
ifneq ($(filter zcu104_vcu zcu104_trd,$(AMD_ZCU104_PL)),)
include device/amd/common/shared/media/codec2_v4l2/BoardConfig.mk
# VCU encode needs contiguous memory on top of the display's (no IOMMU): scrcpy 1080p takes ~200 MB of CMA (virtual
# display + NV12 + bitstream pool + reference frames) while ~350 MB are in use at idle (minigbm puts scanout-capable
# buffers in CMA). 256M failed ("Failed to fetch linear block"), 512M too; 1024M cannot be reserved (CmaTotal 0);
# 768M ran 60 s of 1080p cleanly (2026-12-11). AMD's VCU TRD uses cma=1700M on 4 GB boards.
BOARD_KERNEL_CMDLINE := $(filter-out cma=%,$(BOARD_KERNEL_CMDLINE)) cma=768M
endif

BOARD_BOOTCONFIG += androidboot.hardware=zcu104
# SD1 on the axi bus (mainline/6.x DT; 4.19 used amba/): by-name links for fstab and first stage mount
# Off (2026-12-10): Android lives on the M.2 SATA SSD now; the SD card only holds BOOT.BIN
#BOARD_BOOTCONFIG += androidboot.boot_devices=axi/ff170000.mmc
# PS SATA (CEVA AHCI, ahci@fd0c0000) with the M.2 SATA SSD: all Android partitions (boot_a/b, vendor_boot_a/b, misc,
# metadata, super, userdata) by GPT name, as on the SD card before
#BOARD_BOOTCONFIG += androidboot.boot_devices=axi/fd0c0000.ahci
# Android on the SD card or the SSD (2026-12-10, android.env, see bootfw/uboot_android.config): U-Boot passes
# androidboot.boot_part_uuid = the chosen disk's misc partition, init then uses only that disk and ignores
# boot_devices. boot_devices (both disks) is the fallback for a boot without it (manual U-Boot commands); with
# Android on both disks that fallback is ambiguous, so keep the U-Boot boot command.
BOARD_BOOTCONFIG += androidboot.boot_devices=axi/ff170000.mmc,axi/fd0c0000.ahci
