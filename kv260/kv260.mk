# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD Kria KV260 product (lunch kv260-cp4a-userdebug). Product layout as dragonboard db845c.mk.
# Display: PS DP to a monitor (modes from its EDID; lima renders up to 1920x1080 on the Mali-400 MP2).
# CPU only (2026-12-17): no PL design, QSPI boot firmware without a bitstream (a17_5_bootfw.sh kv260), DHCP only.
#

$(call inherit-product, device/amd/common/full.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit_only.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base.mk)
$(call inherit-product, device/amd/common/shared/graphics/drm_hwcomposer/device.mk)
$(call inherit-product, device/amd/common/shared/graphics/minigbm_gd/device.mk)
ifeq ($(TARGET_AMD_GPU),swangle)
$(call inherit-product, device/amd/common/shared/graphics/swangle/device.mk)
else
$(call inherit-product, device/amd/common/shared/graphics/mesa_lima/device.mk)
endif
$(call inherit-product, device/amd/kv260/device.mk)

# Off 2026-12-17: 720p default as the ZCU104 (same Mali-400 MP2, fill-bound; see zcu104.mk)
#PRODUCT_VENDOR_PROPERTIES += \
#    ro.sf.lcd_density=213
# 1280x720 by default (drm_hwcomposer patch 0002), density 160; Settings > Display still picks any monitor mode
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.preferred_mode=1280x720@60 \
    ro.sf.lcd_density=160

# drm_hwcomposer asynchronous present (patches/external/drm_hwcomposer/0003, kernel/patches/0021), as zcu104.mk
# (the 2026-12-17 headless start + DP hot-plug deadlock is fixed in 0003, see zcu104.mk)
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.async_present=1

PRODUCT_NAME := kv260
PRODUCT_DEVICE := kv260
PRODUCT_BRAND := AMD
PRODUCT_MODEL := KV260
PRODUCT_MANUFACTURER := AMD
