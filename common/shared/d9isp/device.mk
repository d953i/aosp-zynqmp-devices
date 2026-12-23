# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# d9ISP pipelines (unified d9isp kernel driver) with the vendor.amd.hardware.d9isp HAL (see Android.bp): every ISP
# block's V4L2 controls for Open Camera's ISP panel. Included by device/amd/kv260/device.mk (kv260_plc).
#
PRODUCT_PACKAGES += \
    vendor.amd.hardware.d9isp-service
