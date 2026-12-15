# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# ZCU104 kernel and device tree from vendor/amd/zcu104/kernel (built from the Android common kernel
# android17-6.18 by device/amd/scripts/a17_4_kernel.sh; the dtb matches the PL design of scripts/zcu104_pl.conf).
# Without a kernel the build still runs (product config / system images only), boot.img and
# vendor_boot.img are then skipped.
#

AMD_ZCU104_KERNEL_DIR := vendor/amd/zcu104/kernel

ifneq ($(wildcard $(AMD_ZCU104_KERNEL_DIR)/Image),)
TARGET_NO_KERNEL := false
# Image itself is installed as "kernel" by zcu104-vendor.mk (PRODUCT_COPY_FILES)
BOARD_PREBUILT_DTBIMAGE_DIR := $(AMD_ZCU104_KERNEL_DIR)/dtb/generic
BOARD_VENDOR_RAMDISK_KERNEL_MODULES := $(wildcard $(AMD_ZCU104_KERNEL_DIR)/modules/*.ko)
else
$(warning vendor/amd/zcu104/kernel/Image missing: building without boot.img / vendor_boot.img)
TARGET_NO_KERNEL := true
BOARD_INCLUDE_DTB_IN_BOOTIMG :=
endif
