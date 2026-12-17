# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# KV260 board blobs: kernel. The display needs no EDID override (real monitor on the PS DP).
#

# boot.img kernel: LZ4-compressed (2026-12-10: ~1/3 of the Image to read from the SD card; U-Boot decompresses)
ifneq ($(wildcard vendor/amd/kv260/kernel/Image),)
PRODUCT_COPY_FILES += \
    vendor/amd/kv260/kernel/Image.lz4:kernel
#    vendor/amd/kv260/kernel/Image:kernel
endif
