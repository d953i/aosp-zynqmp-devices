# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Updater: OTA client for the A/B updates of a17_8_ota.sh (2026-12-26). The server's address comes from an overlay of
# res/values/config.xml, if there is one (device/amd/common/overlay_ota, not in the public repos), or from the user.
PRODUCT_PACKAGES += Updater
DEVICE_PACKAGE_OVERLAYS += $(wildcard device/amd/common/overlay_ota)
PRODUCT_COPY_FILES += \
    device/amd/common/shared/apps/updater/default-permissions-updater.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/default-permissions/default-permissions-updater.xml
