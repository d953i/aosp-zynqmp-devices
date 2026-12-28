#
# AMD ZynqMP boards - common device configuration (dragonboard device-common.mk layout). The board's
# device.mk sets TARGET_HARDWARE (= androidboot.hardware, ro.hardware) and includes this file last.
#

ifeq ($(TARGET_HARDWARE),)
$(error TARGET_HARDWARE must be set by device/amd/<board>/device.mk before including device-common.mk)
endif

# Android 17 (API 37); VINTF target-level 202604 in manifest.xml
PRODUCT_SHIPPING_API_LEVEL := 37
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false

# Dynamic partitions (super)
PRODUCT_BUILD_SUPER_PARTITION := true
PRODUCT_USE_DYNAMIC_PARTITIONS := true

# A/B: boot control HAL (default: bootloader_control in misc, read by U-Boot's ANDROID_AB) and the A/B updater,
# as dragonboard db845c / yukawa (plain A/B, no virtual_ab_ota.mk)
PRODUCT_PACKAGES += \
    com.android.hardware.boot \
    update_engine \
    update_engine_sideload \
    update_verifier \
    otapreopt_script \
    cppreopts.sh
PRODUCT_PACKAGES_DEBUG += \
    bootctl \
    update_engine_client

# OTA packages (m otapackage, a17_8_ota.sh): without a recovery the build leaves the rule out unless this is set (2026-12-26)
PRODUCT_BUILD_GENERIC_OTA_PACKAGE := true

# fstab: first stage mount from the vendor ramdisk (boot v4 vendor_boot) + /vendor/etc for the rest. dragonboard puts
# it in the generic ramdisk, but its vendor ramdisk always has kernel modules; ours (drivers built in) would be empty,
# and the build fails on an empty vendor_ramdisk (fileslist: lstat vendor_ramdisk).
PRODUCT_COPY_FILES += \
    device/amd/common/fstab.common:$(TARGET_COPY_OUT_VENDOR_RAMDISK)/first_stage_ramdisk/fstab.$(TARGET_HARDWARE) \
    device/amd/common/fstab.common:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.$(TARGET_HARDWARE)

# Vendor and boot security patch levels = the platform's (as cuttlefish shared/device.mk). Without them
# ro.vendor.build.security_patch was empty and ro.vendor.boot_security_patch missing, and the KeyMint HAL could not
# tell Keystore its patch levels ("Failed to retrieve boot patchlevel", "failed to match patchlevel regex", 2026-12-15).
VENDOR_SECURITY_PATCH = $(PLATFORM_SECURITY_PATCH)
BOOT_SECURITY_PATCH = $(PLATFORM_SECURITY_PATCH)
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.boot_security_patch=$(BOOT_SECURITY_PATCH)

# zram
PRODUCT_VENDOR_PROPERTIES += \
    persist.sys.zram_enabled=1

# AOT-compile the always-on UI with the "speed" filter: without a build-time profile dexpreopt gives apps only
# "verify" (95 of 102 packages on 2026-12-11), so SystemUI and the launcher ran interpreted/JIT on the 1.3 GHz A53s
# (SystemUI main thread 50-80% CPU and its GC another 40% during a shade swipe)
PRODUCT_DEXPREOPT_SPEED_APPS += \
    SystemUI \
    Launcher3QuickStep

PRODUCT_COPY_FILES += \
    device/amd/common/init.common.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/init.$(TARGET_HARDWARE).rc \
    frameworks/base/data/keyboards/Generic.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/$(TARGET_HARDWARE).kl \
    device/amd/common/early_ip.sh:$(TARGET_COPY_OUT_VENDOR)/bin/early_ip.sh

PRODUCT_VENDOR_PROPERTIES += \
    debug.stagefright.c2inputsurface=-1

# InputDispatcher (system_server) logs several Info lines per mouse movement on a desktop mouse ("Re-enqueuing
# synthetic HOVER_MOVE", "Skipping redundant synthetic HOVER_MOVE", "Dropping event because no targets were found"):
# ~3000 lines per session on 2026-12-11. Warnings and errors only (log_tag_prop, vendor_init may set it).
PRODUCT_VENDOR_PROPERTIES += \
    log.tag.InputDispatcher=W

# A touch wakes the screen, on every touch screen (LCD panel, USB touch monitor; frameworks/native patch 0002, 2026-12-28)
PRODUCT_SYSTEM_PROPERTIES += \
    ro.input.touch_wakes_screen=true

# Persistent logging on eng/userdebug (2026-12-17, to keep the logs of a freeze or a soft restart): logcatd writes
# all buffers, kernel included, to /data/misc/logd/logcat* (2 MB per file, 256 files), as "logpersist.start" does.
# Off on a running board: adb shell su 0 logpersist.stop. Product partition: vendor build.prop may not set this one.
# logd ring buffers 16 MiB each (default 256 KiB held ~1 minute of a session; a hwcomposer restart on 2026-12-17
# had already pushed its own cause out of the buffer when it was read).
# Off 2026-12-17: ro.logd.size=16M has no effect: AOSP 17 logd (LogSize.cpp, b/196856709) takes the size
# properties on debuggable builds only for ro.hardware.type=automotive or ro.hardware=android-desktop, so the
# buffers stay 256 KiB (checked on the ZCU104). logcatd above keeps everything anyway; "logcat -G 16M" still works
# live until the next reboot.
#    ro.logd.size=16M
ifneq ($(TARGET_BUILD_VARIANT),user)
PRODUCT_PRODUCT_PROPERTIES += \
    persist.logd.logpersistd=logcatd \
    persist.logd.logpersistd.buffer=all
endif
