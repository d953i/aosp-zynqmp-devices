#
# AMD Zynq UltraScale+ MPSoC (ZynqMP) boards - common board configuration for AOSP 17.
# Modelled on AOSP device/linaro/dragonboard BoardConfigCommon.mk + db845c/BoardConfig.mk; differences:
# non-GKI kernel with the drivers built in (no *_dlkm), real A/B selected by U-Boot (bootmeth_android +
# ANDROID_AB) instead of dragonboard's fixed _a slot, plain A/B instead of Virtual A/B (kept from AOSP 16 on linux-xlnx, which had no
# dm-user for snapuserd; the Android common kernel has it, so Virtual A/B as NXP is possible later), Mali-400 graphics from the GloDroid stack (shared/graphics/{mesa_lima,minigbm_gd}).
# Included by device/amd/<board>/BoardConfig.mk.
#

# 4x Cortex-A53, arm64 only
TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-a
TARGET_CPU_ABI := arm64-v8a
TARGET_CPU_VARIANT := cortex-a53
TARGET_BOARD_PLATFORM := zynqmp

TARGET_NO_BOOTLOADER := true
TARGET_NO_KERNEL := false
TARGET_NO_RECOVERY := true

# A/B (as dragonboard AB_OTA_UPDATER/AB_OTA_PARTITIONS); slots chosen by U-Boot from the misc BCB
AB_OTA_UPDATER := true
AB_OTA_PARTITIONS += \
    boot \
    vendor_boot \
    system \
    vendor \
    system_ext \
    product

# Boot images: boot.img v4 (kernel + generic ramdisk) + vendor_boot (vendor ramdisk, dtb, bootconfig), as db845c
# SD boot with GBL; booted by U-Boot's bootmeth_android (plan D4)
BOARD_BOOT_HEADER_VERSION := 4
BOARD_MKBOOTIMG_ARGS := --header_version $(BOARD_BOOT_HEADER_VERSION)
BOARD_MKBOOTIMG_ARGS += --base 0x0 --kernel_offset 0x200000 --ramdisk_offset 0x4000000
BOARD_MKBOOTIMG_ARGS += --pagesize 4096
INTERNAL_VENDOR_BOOTIMAGE_ARGS += --pagesize 4096
BOARD_INCLUDE_DTB_IN_BOOTIMG := true
BOARD_RAMDISK_USE_LZ4 := true
BOARD_BOOTIMAGE_PARTITION_SIZE := 67108864              # 64M
BOARD_VENDOR_BOOTIMAGE_PARTITION_SIZE := 33554432       # 32M
BOARD_FLASH_BLOCK_SIZE := 4096

# Filesystems, as dragonboard: erofs for the read-only partitions, f2fs userdata
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := erofs
TARGET_USERIMAGES_USE_F2FS := true
BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE := f2fs
BOARD_F2FS_BLOCKSIZE := 4096
TARGET_COPY_OUT_VENDOR := vendor
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := erofs
TARGET_COPY_OUT_SYSTEM_EXT := system_ext
BOARD_SYSTEM_EXTIMAGE_FILE_SYSTEM_TYPE := erofs
TARGET_COPY_OUT_PRODUCT := product
BOARD_PRODUCTIMAGE_FILE_SYSTEM_TYPE := erofs
BOARD_USERDATAIMAGE_PARTITION_SIZE := 4294967296        # image only; /data is formattable

# Dynamic partitions, plain A/B: super holds both slots (system_a/_b ...), 8G on the card (a17_sd_install.sh),
# each slot's group at most half of super minus the metadata
BOARD_USES_METADATA_PARTITION := true
TARGET_USE_DYNAMIC_PARTITIONS := true
BOARD_BUILD_SUPER_IMAGE_BY_DEFAULT := true
BOARD_SUPER_PARTITION_SIZE := 8589934592                # 8G
BOARD_SUPER_PARTITION_METADATA_DEVICE := super
BOARD_SUPER_PARTITION_GROUPS := amd_dynamic_partitions
BOARD_AMD_DYNAMIC_PARTITIONS_PARTITION_LIST := system vendor system_ext product
BOARD_AMD_DYNAMIC_PARTITIONS_SIZE := 4290772992         # (super - 8M metadata) / 2

PRODUCT_FULL_TREBLE := true
BOARD_VNDK_VERSION := current

# Kernel command line (board files add console/display). androidboot.* go to bootconfig (boot v4), as db845c.
BOARD_KERNEL_CMDLINE += earlycon init=/init printk.devkmsg=on
BOARD_KERNEL_CMDLINE += firmware_class.path=/vendor/firmware/
BOARD_KERNEL_CMDLINE += deferred_probe_timeout=30
BOARD_KERNEL_CMDLINE += cma=256M
# Serial console: errors and warnings only (user 2026-12-10). init logs almost every action to the kernel log
# (printk.devkmsg=on); printed at 115200 baud it filled the UART and the console shell lagged. All of it stays in
# dmesg and logcat.
BOARD_KERNEL_CMDLINE += loglevel=4
BOARD_BOOTCONFIG += androidboot.verifiedbootstate=orange
# SELinux enforcing (2026-12-10, after the boot logs were cleared of denials). For debugging on userdebug:
# adb root; adb shell setenforce 0
# Off (2026-12-10): permissive during the bring-up
#BOARD_BOOTCONFIG += androidboot.selinux=permissive
# Audio: the only ALSA card is DisplayPort (playback only, kernel DRM_ZYNQMP_DPSUB_AUDIO): the AIDL default HAL's
# primary input (Built-In Mic, card 0) would fail to open, so its input streams are simulated (silence)
BOARD_BOOTCONFIG += androidboot.audio.tinyalsa.simulate_input=true

BOARD_SEPOLICY_DIRS += device/amd/common/sepolicy
# Wi-Fi with a USB adapter: supplicant, hostapd, HAL library, sepolicy
include device/amd/common/shared/wifi/BoardConfig.mk
DEVICE_MANIFEST_FILE := device/amd/common/manifest.xml

# Graphics: drm_hwcomposer (composer3) + GloDroid minigbm + Mesa lima on the Mali-400 MP2 (default), or
# ANGLE/SwiftShader without a GPU driver (TARGET_AMD_GPU=swangle in the environment)
TARGET_AMD_GPU ?= lima
include device/amd/common/shared/graphics/drm_hwcomposer/BoardConfig.mk
include device/amd/common/shared/graphics/minigbm_gd/BoardConfig.mk
ifeq ($(TARGET_AMD_GPU),swangle)
BOARD_SEPOLICY_DIRS += device/amd/common/shared/graphics/swangle/sepolicy
else
include device/amd/common/shared/graphics/mesa_lima/BoardConfig.mk
endif

# dexpreopt on the build host, as dragonboard (works on an Ubuntu 24.04 build host)
ifeq ($(HOST_OS),linux)
  ifeq ($(WITH_DEXPREOPT),)
    WITH_DEXPREOPT := true
    WITH_DEXPREOPT_PIC := true
  endif
endif

# Kernel Image / board blobs from vendor/amd are copied with PRODUCT_COPY_FILES
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true
