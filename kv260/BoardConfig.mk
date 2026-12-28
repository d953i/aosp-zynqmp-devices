# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD Kria KV260 board configuration (AOSP 17 QPR2, Android common kernel android17-6.18).
# Boot: QSPI boot firmware (FSBL/PMU/TF-A/U-Boot in Image A or B, a17_5_bootfw.sh kv260) -> U-Boot's Android bootmeth
# loads boot_<slot> + vendor_boot_<slot> from the SD card (SD1, mmc 1; bootfw/kv260/uboot_android.config). Both KV260
# SOM device trees are in vendor_boot (production SOM with eMMC / starter-kit SOM): U-Boot picks one (adtb_idx).
# CPU only, or with the PL design kv260_plc on the SD card (scripts/kv260_pl.conf).
#

include device/amd/common/BoardConfigCommon.mk
-include vendor/amd/kv260/BoardConfigVendor.mk

TARGET_BOOTLOADER_BOARD_NAME := kv260

# PS UART1 = the carrier's micro-USB UART (JTAG/UART connector J4)
BOARD_KERNEL_CMDLINE += console=ttyPS1,115200
# As the KV260 Ubuntu image: PL clocks stay on without a PL design that claims them
BOARD_KERNEL_CMDLINE += clk_ignore_unused

# PL design of the build (KV260_PL in kv260_pl.conf, written by a17_4_kernel.sh; 2026-12-17): with the VCU
# (kv260_plc), the Codec2 V4L2 service's sepolicy and CMA for VCU encode/decode, as the ZCU104 (zcu104 BoardConfig.mk:
# 768M; the KV260 has 4 GB, but CMA has to be below 4 GB: 2 GB there, as on the ZCU104)
-include vendor/amd/kv260/kernel/pl.mk
ifeq ($(AMD_KV260_PL),kv260_plc)
include device/amd/common/shared/media/codec2_v4l2/BoardConfig.mk
BOARD_KERNEL_CMDLINE := $(filter-out cma=%,$(BOARD_KERNEL_CMDLINE)) cma=768M
# cameras of the design: the ISP register blocks without a V4L2 driver as /dev/uio* (zynqmp-kv260-vcu.dtso)
# Off 2026-12-17: no generic-uio nodes any more (unified d9isp driver)
#BOARD_KERNEL_CMDLINE += uio_pdrv_genirq.of_id=xlnx,generic-uio
# the ISP pipelines' HAL (vendor.amd.hardware.d9isp: sepolicy, framework matrix), 2026-12-17
include device/amd/common/shared/d9isp/BoardConfig.mk
endif

# R5 cores (RPU) and the board EEPROMs: their HALs' sepolicy and compatibility matrices, as the ZCU104 (2026-12-18)
include device/amd/common/shared/rpu/BoardConfig.mk
include device/amd/common/shared/eeprom/BoardConfig.mk

BOARD_BOOTCONFIG += androidboot.hardware=kv260
# SD card on the carrier = SD1 (mmcblk1 on the production SOM, whose eMMC is SD0 ff160000.mmc). U-Boot also passes
# androidboot.boot_part_uuid (the card's misc partition): init then takes its partitions only from that disk.
# Off 2026-12-24 (+ the SOM's eMMC, Android without an SD card):
#BOARD_BOOTCONFIG += androidboot.boot_devices=axi/ff170000.mmc
BOARD_BOOTCONFIG += androidboot.boot_devices=axi/ff170000.mmc,axi/ff160000.mmc
