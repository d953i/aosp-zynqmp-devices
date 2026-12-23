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

# PL design of the build (KV260_PL in kv260_pl.conf, written by a17_4_kernel.sh; 2026-12-17): kv260_plc has the VCU
# (encoder + decoder): their firmware (the built-in drivers load it at probe: vendor ramdisk /lib/firmware, plus
# /vendor/firmware), the Codec2 V4L2 service (MediaCodec: screen recording, scrcpy, video playback) and the demo
# video, as the ZCU104 with zcu104_vcu (zcu104/device.mk)
-include vendor/amd/kv260/kernel/pl.mk
ifeq ($(AMD_KV260_PL),kv260_plc)
PRODUCT_COPY_FILES += \
    vendor/amd/common/firmware/vcu/al5e.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5e.fw \
    vendor/amd/common/firmware/vcu/al5e_b.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5e_b.fw \
    vendor/amd/common/firmware/vcu/al5e.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5e.fw \
    vendor/amd/common/firmware/vcu/al5e_b.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5e_b.fw \
    vendor/amd/common/firmware/vcu/al5d.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5d.fw \
    vendor/amd/common/firmware/vcu/al5d_b.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5d_b.fw \
    vendor/amd/common/firmware/vcu/al5d.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5d.fw \
    vendor/amd/common/firmware/vcu/al5d_b.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5d_b.fw
# the AP1302 ISP of the IAS0 camera: its firmware for the AR1335 (built-in ap1302 driver, probe; zynqmp-kv260-vcu.dtso)
PRODUCT_COPY_FILES += \
    vendor/amd/kv260/firmware/ap1302_ar1335_single_fw.bin:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/ap1302_ar1335_single_fw.bin \
    vendor/amd/kv260/firmware/ap1302_ar1335_single_fw.bin:$(TARGET_COPY_OUT_VENDOR)/firmware/ap1302_ar1335_single_fw.bin
# userdebug/eng: media-ctl to set the camera pipelines' formats (sensor -> CSI-2 RX -> ... -> scaler), as the KV260
# Linux image's configure scripts do (v4l2-ctl comes with codec2_v4l2)
PRODUCT_PACKAGES_DEBUG += media-ctl
$(call inherit-product, device/amd/common/shared/media/codec2_v4l2/device.mk)
$(call inherit-product-if-exists, device/amd/common/shared/media/demo_video/device.mk)
# camera app for the three cameras (external camera HAL: kernel patches 0045/0047 set the pipelines, HAL patch for
# RGB24), with an ISP panel through the d9ISP HAL (2026-12-17)
$(call inherit-product, device/amd/common/shared/d9isp/device.mk)
$(call inherit-product, device/amd/common/shared/apps/opencamera/device.mk)
endif

# R5 cores (RPU) as remoteproc + rpmsg (kernel/patches/0054): firmware, the vendor.amd.hardware.rpu HAL, rpu_tool and
# RpuDemo, as the ZCU104 (2026-12-18). The KV260 build of the firmware has no UART output (UART0 is off here).
AMD_RPU_FIRMWARE := kv260_rpu0.elf
$(call inherit-product, device/amd/common/shared/rpu/device.mk)

# Board EEPROMs (SOM and carrier, IPMI FRU): the vendor.amd.hardware.eeprom HAL and eeprom_tool (2026-12-18)
$(call inherit-product, device/amd/common/shared/eeprom/device.mk)

# Google Chrome preinstalled (/product/app/GoogleChrome) when its APK is in that module's prebuilt/ (not in git)
$(call inherit-product-if-exists, device/amd/common/shared/apps/google_chrome/device.mk)

# Display: the DPSUB; drm_hwcomposer leaves layers that need scaling to the GPU (the DPSUB does not scale), as the ZCU104
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.scale_with_gpu=1

PRODUCT_VENDOR_PROPERTIES += ro.soc.manufacturer=AMD
PRODUCT_VENDOR_PROPERTIES += ro.soc.model=XCK26

TARGET_HARDWARE := kv260
include device/amd/common/device-common.mk
