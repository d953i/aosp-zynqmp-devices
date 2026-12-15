# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Video demo for the VCU decoder: Next Player (app drawer) + two 10 s clips, H.264 720p30 and HEVC 1080p30, in
# Movies/Demo after the first boot. See README.md. Inherited if it exists: a17_3_prep_device.sh fetches the APK
# (prebuilt/fetch.list) and removes this directory with DEMO_VIDEO=0.
#
LOCAL_DEMO_VIDEO := device/amd/common/shared/media/demo_video

PRODUCT_PACKAGES += \
    NextPlayer \
    DemoClips

PRODUCT_COPY_FILES += \
    $(LOCAL_DEMO_VIDEO)/clips/BigBuckBunny_H264_720p30.mp4:$(TARGET_COPY_OUT_PRODUCT)/media/demo_video/BigBuckBunny_H264_720p30.mp4 \
    $(LOCAL_DEMO_VIDEO)/clips/BigBuckBunny_HEVC_1080p30.mp4:$(TARGET_COPY_OUT_PRODUCT)/media/demo_video/BigBuckBunny_HEVC_1080p30.mp4 \
    $(LOCAL_DEMO_VIDEO)/LICENSES.txt:$(TARGET_COPY_OUT_PRODUCT)/media/demo_video/LICENSES.txt

# The player may read videos without asking (granted on the first boot of a new build); DemoClips has no launcher icon
# and must get BOOT_COMPLETED without having been started once
PRODUCT_COPY_FILES += \
    $(LOCAL_DEMO_VIDEO)/default-permissions-demo_video.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/default-permissions/default-permissions-demo_video.xml \
    $(LOCAL_DEMO_VIDEO)/sysconfig-demo_video.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/sysconfig/sysconfig-demo_video.xml
