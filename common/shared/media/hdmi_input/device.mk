# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# HDMI Input viewer/recorder (app drawer) for the external camera HAL's video input (ZCU104 TRD HDMI RX). The
# camera permission is granted on the first boot of a new build.
#
LOCAL_HDMI_INPUT := device/amd/common/shared/media/hdmi_input

PRODUCT_PACKAGES += \
    HdmiInput

PRODUCT_COPY_FILES += \
    $(LOCAL_HDMI_INPUT)/default-permissions-hdmi_input.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/default-permissions/default-permissions-hdmi_input.xml
