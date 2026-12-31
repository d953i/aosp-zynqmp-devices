# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# AMD ZCU104 (XCZU7EV) device configuration (dragonboard db845c/device.mk layout).
#

# PS DDR 2 GB (the 16 GB SODIMM is PL memory)
$(call inherit-product, frameworks/native/build/phone-xhdpi-2048-dalvik-heap.mk)

# Board blobs: kernel (vendor/amd/zcu104)
$(call inherit-product, vendor/amd/zcu104/zcu104-vendor.mk)

# USB0 (DWC3) is a host-only port on the ZCU104 (no OTG/device mode; dr_mode "host" in zynqmp-zcu104-revC.dts:
# keyboard, mouse, webcams), so no ADB gadget: adb over Ethernet only (tcp 5555), as the KV260.
# The old gadget setup (init.common.usb.rc) had no UDC to bind, and init + adbd retried every ~1 s forever
# ("couldn't find an available UDC", "bcdVersion must be 0x0100", "timed out while waiting for FUNCTIONFS_BIND").
#PRODUCT_COPY_FILES += \
#    device/amd/common/init.common.usb.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.zcu104.usb.rc \
#    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml

# VCU H.264/HEVC encoder firmware (Allegro v2019.2, vendor/amd/common/firmware/vcu), used when the PL design has the
# VCU (ZCU104_PL=zcu104_vcu, scripts/zcu104_pl.conf). The built-in allegro-dvt driver asks for it at probe, before
# /vendor is mounted: vendor ramdisk /lib/firmware, and /vendor/firmware for later requests. 140 KB.
PRODUCT_COPY_FILES += \
    vendor/amd/common/firmware/vcu/al5e.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5e.fw \
    vendor/amd/common/firmware/vcu/al5e_b.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5e_b.fw \
    vendor/amd/common/firmware/vcu/al5e.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5e.fw \
    vendor/amd/common/firmware/vcu/al5e_b.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5e_b.fw
# VCU decoder firmware (AMD vcu-firmware master, revision d20260909 as the driver) for the built-in al5d driver (zcu104_vcu dts): it loads it at
# probe as well, so vendor ramdisk + /vendor/firmware like the encoder's. 60 KB.
PRODUCT_COPY_FILES += \
    vendor/amd/common/firmware/vcu/al5d.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5d.fw \
    vendor/amd/common/firmware/vcu/al5d_b.fw:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/al5d_b.fw \
    vendor/amd/common/firmware/vcu/al5d.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5d.fw \
    vendor/amd/common/firmware/vcu/al5d_b.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5d_b.fw

# R5 cores (RPU) as remoteproc + rpmsg: firmware, the vendor.amd.hardware.rpu HAL and rpu_tool
$(call inherit-product, device/amd/common/shared/rpu/device.mk)

# Board ID EEPROM (at24): the vendor.amd.hardware.eeprom HAL and eeprom_tool
$(call inherit-product, device/amd/common/shared/eeprom/device.mk)

# adb over the second USB serial port (PS UART1), for the time without a network
$(call inherit-product, device/amd/common/shared/adb_uart/device.mk)

# Device name = model + the boot firmware's PL design and bitstream build time (Settings > About)
$(call inherit-product, device/amd/common/shared/pl_info/device.mk)

# Google Chrome preinstalled (/product/app/GoogleChrome) when its APK is in that module's prebuilt/ (not in git)
$(call inherit-product-if-exists, device/amd/common/shared/apps/google_chrome/device.mk)

# PL design of the build (ZCU104_PL in zcu104_pl.conf, written by a17_4_kernel.sh): with the VCU, the Codec2 V4L2
# service so MediaCodec (scrcpy, screen recording, camera apps) gets the hardware H.264 encoder
-include vendor/amd/zcu104/kernel/pl.mk
# zcu104_vcu (VCU + rgba2nv12 + 8-plane compositor on a stock ZCU104) and zcu104_trd (AMD's HDMI TRD, with the VCU)
ifneq ($(filter zcu104_vcu zcu104_trd,$(AMD_ZCU104_PL)),)
$(call inherit-product, device/amd/common/shared/media/codec2_v4l2/device.mk)
# Video demo: Next Player + an H.264 and a HEVC clip (not there with DEMO_VIDEO=0 a17_3_prep_device.sh)
$(call inherit-product-if-exists, device/amd/common/shared/media/demo_video/device.mk)
endif
# HDMI input (TRD HDMI RX through the external camera HAL, kernel patch 0031): viewer/recorder app
ifeq ($(AMD_ZCU104_PL),zcu104_trd)
$(call inherit-product, device/amd/common/shared/media/hdmi_input/device.mk)
# The TRD video mixer's primary layer (HDMI TX) scans out ARGB8888 (DRM AR24) only: SurfaceFlinger composes in
# BGRA_8888 (5) instead of RGBA_8888 (patches/frameworks/native/0001 makes it use this for physical displays,
# patches/external/skia/0001 lets RenderEngine draw into BGRA buffers; kernel 0033: mixer alpha in the DRM range)
PRODUCT_VENDOR_PROPERTIES += ro.surface_flinger.default_composition_pixel_format=5
endif

# Display: the DPSUB (no PL) or the PL display compositor (ZCU104_PL=zcu104_vcu, hdl/pl_compositor:
# DRM device "pl-compositor" with hardware planes, the DPSUB only its DisplayPort bridge), picked at run time:
# gralloc takes the first of its kms_driver list that exists (minigbm_gd/device.mk), drm_hwcomposer the card with
# a connector. Neither scales: drm_hwcomposer leaves layers that need scaling to the GPU (without this a scaled
# layer fails the whole plane test).
PRODUCT_VENDOR_PROPERTIES += \
    vendor.hwc.drm.scale_with_gpu=1

# Smoother UI (2026-12-25): the main and drawing threads of the app on top and of SystemUI run as real-time threads (Android's
# own switch, SCHED_FIFO priority 1; SurfaceFlinger and input have 2, the audio threads are not real-time), and the top app stays off
# CPU0, which takes all interrupts and is left for the others (init.common.rc). Notification shade: longest frame of an opening 33 -> 25 ms (swipe 34 -> 28).
# Try without: setprop sys.use_fifo_ui 0; stop; start (adb drops meanwhile: run it with setsid) and
# echo 0-3 > /dev/cpuset/top-app/cpus
PRODUCT_PRODUCT_PROPERTIES += sys.use_fifo_ui=1
PRODUCT_VENDOR_PROPERTIES += ro.vendor.amd.top_app_cpus=1-3

PRODUCT_VENDOR_PROPERTIES += ro.soc.manufacturer=AMD
PRODUCT_VENDOR_PROPERTIES += ro.soc.model=XCZU7EV

TARGET_HARDWARE := zcu104
include device/amd/common/device-common.mk
