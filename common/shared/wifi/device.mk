# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Wi-Fi with a USB adapter (all boards; none has a radio of its own). Kernel driver rtw88_8822bu (kernel/zynqmp_android.config):
# RTL8812BU / RTL8822BU adapters, tested with a TP-Link Archer T3U (2357:012d). An adapter plugged in again while
# Wi-Fi is on works after Wi-Fi off and on: Android keeps the old device.
# The driver has no Wi-Fi Direct (P2P): the feature is not declared, Settings does not show it.
#
PRODUCT_PACKAGES += \
    android.hardware.wifi-service \
    hostapd \
    wpa_supplicant \
    AmdWifiOverlay \
    AmdTetheringOverlay

PRODUCT_PACKAGES_DEBUG += iw

PRODUCT_VENDOR_PROPERTIES += wifi.interface=wlan0

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml \
    device/amd/common/shared/wifi/vendor.amd.wifi.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/vendor.amd.wifi.rc \
    device/amd/common/shared/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf

# Firmware of the adapter and the regulatory database. The built-in driver finds an adapter before /vendor is mounted: vendor
# ramdisk /lib/firmware for that, /vendor/firmware for an adapter plugged in later (as the VCU firmware). USB is up about when
# init has made first_stage_ramdisk its root, so the adapter's firmware is there too.
PRODUCT_COPY_FILES += \
    vendor/amd/common/firmware/rtw88/rtw8822b_fw.bin:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/rtw88/rtw8822b_fw.bin \
    vendor/amd/common/firmware/rtw88/rtw8822b_fw.bin:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/first_stage_ramdisk/lib/firmware/rtw88/rtw8822b_fw.bin \
    vendor/amd/common/firmware/rtw88/rtw8822b_fw.bin:$(TARGET_COPY_OUT_VENDOR)/firmware/rtw88/rtw8822b_fw.bin \
    external/wireless-regdb/regulatory.db:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/regulatory.db \
    external/wireless-regdb/regulatory.db.p7s:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/lib/firmware/regulatory.db.p7s \
    external/wireless-regdb/regulatory.db:$(TARGET_COPY_OUT_VENDOR)/firmware/regulatory.db \
    external/wireless-regdb/regulatory.db.p7s:$(TARGET_COPY_OUT_VENDOR)/firmware/regulatory.db.p7s
