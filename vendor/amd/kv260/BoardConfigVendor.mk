# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# KV260 kernel and device tree from vendor/amd/kv260/kernel (Android common kernel android17-6.18,
# a17_4_kernel.sh). Without a kernel the build still runs (no boot.img / vendor_boot.img).
#

AMD_KV260_KERNEL_DIR := vendor/amd/kv260/kernel

ifneq ($(wildcard $(AMD_KV260_KERNEL_DIR)/Image),)
TARGET_NO_KERNEL := false
# Image itself is installed as "kernel" by kv260-vendor.mk (PRODUCT_COPY_FILES)
BOARD_PREBUILT_DTBIMAGE_DIR := $(AMD_KV260_KERNEL_DIR)/dtb
BOARD_VENDOR_RAMDISK_KERNEL_MODULES := $(wildcard $(AMD_KV260_KERNEL_DIR)/modules/*.ko)
else
$(warning vendor/amd/kv260/kernel/Image missing: building without boot.img / vendor_boot.img)
TARGET_NO_KERNEL := true
BOARD_INCLUDE_DTB_IN_BOOTIMG :=
endif
