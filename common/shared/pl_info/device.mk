# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# PL info: the device name shows the PL design + bitstream build time of the boot firmware (ro.boot.amd_pl, see
# Android.bp). Included by device/amd/zcu104/device.mk.
#
PRODUCT_PACKAGES += \
    PlInfo
