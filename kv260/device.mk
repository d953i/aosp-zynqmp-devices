# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD Kria KV260 device configuration (dragonboard db845c/device.mk layout): K26 SOM (XCK26, Mali-400 MP2,
# 4 GB PS DDR) on the KV260 carrier. USB0 on the carrier is host only (USB5744 hub, 4x USB-A): no ADB gadget,
# adb over Ethernet only.
#

# PS DDR 4 GB on the K26 SOM
$(call inherit-product, frameworks/native/build/phone-xhdpi-4096-dalvik-heap.mk)

# Board blobs: kernel (vendor/amd/kv260)
$(call inherit-product, vendor/amd/kv260/kv260-vendor.mk)

# Device name = model + the boot firmware's PL design (no bitstream: "KV260 · No bitstream"; Settings > About)
$(call inherit-product, device/amd/common/shared/pl_info/device.mk)

# Google Chrome preinstalled (/product/app/GoogleChrome) when its APK is in that module's prebuilt/ (not in git)
$(call inherit-product-if-exists, device/amd/common/shared/apps/google_chrome/device.mk)

# Display: the DPSUB; drm_hwcomposer leaves layers that need scaling to the GPU (the DPSUB does not scale), as the ZCU104
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.scale_with_gpu=1

PRODUCT_VENDOR_PROPERTIES += ro.soc.manufacturer=AMD
PRODUCT_VENDOR_PROPERTIES += ro.soc.model=XCK26

TARGET_HARDWARE := kv260
include device/amd/common/device-common.mk
