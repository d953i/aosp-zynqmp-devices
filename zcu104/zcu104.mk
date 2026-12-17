# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD ZCU104 without a PL design (lunch zcu104-cp4a-userdebug), the default and the one for images shared with
# others: BOOT.BIN without a bitstream, kernel's zynqmp-zcu104-revC.dtb, DP to a monitor with its modes from the
# monitor's EDID, no LCD/touch/PL HDMI, DHCP only. Product layout as dragonboard db845c.mk.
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
$(call inherit-product, device/amd/zcu104/device.mk)

# 1920x1080-class monitor, as the KV260
# Off 2026-12-12 (720p default below)
#PRODUCT_VENDOR_PROPERTIES += \
#    ro.sf.lcd_density=213
# 1280x720 by default (user 2026-12-12): the Mali-400 MP2 is fill-bound, every full-screen frame costs 2.25x more
# GPU time at 1920x1080 (measured: shade 38 -> 137 frames per 10 swipes, encoder path / scrcpy 10 -> 21 fps).
# drm_hwcomposer boots in this mode instead of the monitor's EDID preference (patches/external/drm_hwcomposer/
# 0002); Settings > Display (or cmd display set-user-preferred-display-mode 1920 1080 60.0) still picks any mode.
# Density 160 keeps about the 1080p/213 layout width (1280 dp).
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.preferred_mode=1280x720@60 \
    ro.sf.lcd_density=160

# drm_hwcomposer asynchronous present (patches/external/drm_hwcomposer/0003; /dev/sw_sync from kernel/patches/0021,
# sepolicy sw_sync_device): SurfaceFlinger no longer waits in present for the previous flip (KMS takes one commit
# at a time). Measured 2026-12-13 (user: "merge async as default"): SF main thread 16.3 -> 11.8 ms per frame,
# compositions 51 -> 54 fps in gestures, shade janky frames ~36 -> ~30%. 0: synchronous present as before.
# 2026-12-17: deadlock after a headless start (boot without a monitor) + DP hot-plug under GPU composition (long
# overscroll): a plane without an acquire fence made the queued commit wait on the buffer's implicit write fence, an
# app render gated on the next present fence; drm_hwcomposer exited after 30 s of EBUSY and lima stayed wedged.
# Fixed in 0003 (explicit, already signalled in-fence for such planes): hot-plug + Settings overscroll test 90/90
# rounds clean (unfixed: froze by round 2-5); presents/s as with 0, shade janky frames 79 -> 66%.
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.async_present=1

PRODUCT_NAME := zcu104
PRODUCT_DEVICE := zcu104
PRODUCT_BRAND := AMD
PRODUCT_MODEL := ZCU104
PRODUCT_MANUFACTURER := AMD
