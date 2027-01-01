#
# AMD ZynqMP boards - product contents (dragonboard full.mk without Bluetooth and the Qualcomm
# helpers: these boards have Ethernet, USB host, DisplayPort and no radios; Wi-Fi with a USB adapter since 2026-12-31).
#

$(call inherit-product, $(SRC_TARGET_DIR)/product/updatable_apex.mk)

# overlay/frameworks/base/core/res/res/drawable-sw{600,720}dp-nodpi/default_wallpaper.png: AOSP's tablet default
# wallpaper center-cropped to 16:9 and scaled to exactly 1280x720 (ffmpeg crop + lanczos, user 2026-12-12). The
# original 2160x2400 bitmap became a 20 MB wallpaper buffer that SurfaceFlinger downscaled on the GPU in every
# composition: ~4 ms per display per frame on the Mali-400; launcher compositions 33.8 -> ~22 ms expected (measured
# 21.8 ms with no wallpaper on screen), screen recording / scrcpy 93 -> 127 frames per 6 s run. Drawn 1:1 at 720p.
DEVICE_PACKAGE_OVERLAYS := device/amd/common/overlay
PRODUCT_RUNTIMES := runtime_libart_default
PRODUCT_CHARACTERISTICS := tablet

$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# adb over Ethernet, TCP 5555 (all boards, userdebug): ZCU104 and KV260 have host-only USB ports, no ADB gadget
# (FunctionFS settings unused without the gadget)
#PRODUCT_PRODUCT_PROPERTIES := \
#    persist.adb.nonblocking_ffs=0 \
#    ro.adb.nonblocking_ffs=0
PRODUCT_SYSTEM_PROPERTIES += \
    service.adb.tcp.port=5555

# DRM
PRODUCT_PACKAGES += \
    android.hardware.drm-service.clearkey

# Launcher
PRODUCT_PACKAGES += Launcher3QuickStep

# OTA client (a17_8_ota.sh, ota/ota_server.py)
$(call inherit-product, device/amd/common/shared/apps/updater/device.mk)

# Wi-Fi with a USB adapter (2026-12-31)
$(call inherit-product, device/amd/common/shared/wifi/device.mk)

# Audio: AIDL default HAL (stub primary, USB, remote submix, Bluetooth module), as dragonboard. The Bluetooth module
# stays in audio_policy_configuration.xml even without BT hardware: the HAL's VINTF always declares IModule/bluetooth
# and audioserver blocks boot waiting for it
PRODUCT_PACKAGES += \
    audio.usb.default \
    audio.r_submix.default \
    tinyplay \
    tinycap \
    tinymix \
    tinypcminfo \
    com.android.hardware.audio
PRODUCT_VENDOR_PROPERTIES += media.c2.hal.selection=aidl
USE_XML_AUDIO_POLICY_CONF := 1
PRODUCT_COPY_FILES += \
    device/amd/common/etc/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    hardware/interfaces/audio/aidl/default/audio_effects_config.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects_config.xml \
    frameworks/av/services/audiopolicy/config/bluetooth_audio_policy_configuration_7_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration_7_0.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/usb_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/usb_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml \
    frameworks/av/services/audiopolicy/config/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml

# Sounds on by default (user 2026-12-13): the primary output is the DisplayPort audio (kernel
# DRM_ZYNQMP_DPSUB_AUDIO); full_base.mk brings the AOSP sound files and the
# ringtone/notification defaults, SettingsProvider turns touch/lock/power sounds on. Default volumes higher than
# AOSP's (system 5 of 7, media 11 of 15): the DP sink (monitor) has its own volume.
PRODUCT_PRODUCT_PROPERTIES += \
    ro.config.system_vol_default=5 \
    ro.config.media_vol_default=11 \
    ro.config.alarm_alert=Argon.ogg
# Off (2026-12-13, user: "add sound to android original boot animation, dont create our own"): own animation
#PRODUCT_COPY_FILES += \
#    device/amd/common/bootanimation/bootanimation.zip:$(TARGET_COPY_OUT_PRODUCT)/media/bootanimation.zip
# Boot sound with the stock Android boot animation (patches/frameworks/base/0004: played once per normal boot on
# the SYSTEM stream; persist.sys.bootanim.play_sound=0 mutes it): AOSP's pixiedust.ogg notification
# (frameworks/base/data/sounds/notifications/ogg) as WAV 48 kHz stereo 16 bit, the format bootanimation plays
# (ffmpeg -i pixiedust.ogg -ar 48000 -ac 2 -c:a pcm_s16le -map_metadata -1 bootsound.wav)
PRODUCT_COPY_FILES += \
    device/amd/common/etc/bootsound.wav:$(TARGET_COPY_OUT_PRODUCT)/media/bootsound.wav

# Media codecs (software)
PRODUCT_COPY_FILES += \
    device/amd/common/etc/media_codecs.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs.xml \
    frameworks/av/media/libeffects/data/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_video.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_video.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_audio.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_audio.xml
PRODUCT_COPY_FILES += \
    device/amd/common/seccomp_policy/mediaswcodec.policy:$(TARGET_COPY_OUT_VENDOR)/etc/seccomp_policy/mediacodec.policy \
    device/amd/common/seccomp_policy/mediaswcodec.policy:$(TARGET_COPY_OUT_VENDOR)/etc/seccomp_policy/mediaswcodec.policy

PRODUCT_COPY_FILES += \
    device/amd/common/etc/permissions/android.software.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.xml \
    frameworks/native/data/etc/android.software.credentials.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.credentials.xml

# credentials: Settings > Passwords & accounts of this version expects the credential manager and closed without it

# External (USB/UVC) camera: AIDL provider (as NXP imx8mp). The HIDL @2.4 one needs hwservicemanager, which is not
# installed for shipping API 36 ("start hwservicemanager ... not found", board 2026-12-09). VINTF in manifest.xml.
PRODUCT_PACKAGES += \
    android.hardware.camera.provider-V1-external-service
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml \
    device/amd/common/etc/media_profiles.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    device/amd/common/etc/external_camera_config.xml:$(TARGET_COPY_OUT_VENDOR)/etc/external_camera_config.xml

# Keymint, gatekeeper (no TEE), health, power, thermal
PRODUCT_PACKAGES += \
    com.android.hardware.keymint.rust_nonsecure
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.keystore.app_attest_key.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.keystore.app_attest_key.xml
PRODUCT_PACKAGES += \
    com.android.hardware.gatekeeper.nonsecure \
    com.google.cf.health \
    android.hardware.power-service.example \
    android.hardware.power.stats-service.example \
    com.android.hardware.thermal

# No suspend on a bench board
PRODUCT_PACKAGES += \
    suspend_blocker

PRODUCT_HOST_PACKAGES := \
    dtc \
    fdtoverlay \
    mkbootimg

PRODUCT_COPY_FILES += \
    device/amd/common/ueventd.common.rc:$(TARGET_COPY_OUT_VENDOR)/etc/ueventd.rc \
    frameworks/native/data/etc/android.software.cts.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.cts.xml \
    frameworks/native/data/etc/android.software.app_widgets.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.app_widgets.xml \
    frameworks/native/data/etc/android.software.backup.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.backup.xml \
    frameworks/native/data/etc/android.software.voice_recognizers.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.voice_recognizers.xml \
    frameworks/native/data/etc/android.hardware.ethernet.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.ethernet.xml \
    frameworks/native/data/etc/android.software.print.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.print.xml \
    frameworks/native/data/etc/android.hardware.usb.host.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.host.xml \
    frameworks/native/data/etc/android.software.device_admin.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.device_admin.xml
