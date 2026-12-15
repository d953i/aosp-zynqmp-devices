# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Board ID EEPROM (at24) with the vendor.amd.hardware.eeprom HAL (see Android.bp). Included by
# device/amd/zcu104/device.mk.
#
PRODUCT_PACKAGES += \
    vendor.amd.hardware.eeprom-service \
    eeprom_tool
