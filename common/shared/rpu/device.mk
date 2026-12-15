# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# RPU (2x Cortex-R5F) as Linux remoteproc + rpmsg, with the vendor.amd.hardware.rpu HAL (see Android.bp).
# Included by device/amd/zcu104/device.mk.
#
PRODUCT_PACKAGES += \
    vendor.amd.hardware.rpu-service \
    rpu_tool \
    zcu104_rpu0.elf \
    RpuDemo

# Core 0 starts with the RPU service firmware when the HAL comes up; core 1 has no firmware yet (remoteproc only)
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.rpu.core0.firmware=zcu104_rpu0.elf \
    ro.vendor.rpu.autostart=0
