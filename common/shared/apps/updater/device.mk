# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# OTAUpdate: OTA client for the A/B updates of a17_8_ota.sh (2026-12-26). The server's address comes from an overlay of
# res/values/config.xml, if there is one (device/amd/common/overlay_ota: not in the public repos, or made by
# a17_3_prep_device.sh from OTA_SERVER), or from the user.
PRODUCT_PACKAGES += OTAUpdate
DEVICE_PACKAGE_OVERLAYS += $(wildcard device/amd/common/overlay_ota)
PRODUCT_COPY_FILES += \
    device/amd/common/shared/apps/updater/default-permissions-updater.xml:$(TARGET_COPY_OUT_PRODUCT)/etc/default-permissions/default-permissions-updater.xml

# The builder's own certificate (2026-12-28): a17_3_prep_device.sh copies it here if there is a key ($OTA_KEY). Such an
# image accepts only updates signed with this key (patches/build/soong/0001); without it AOSP's public test key.
ifneq ($(wildcard device/amd/common/security/ota.x509.pem),)
PRODUCT_EXTRA_OTA_KEYS += device/amd/common/security/ota
endif
