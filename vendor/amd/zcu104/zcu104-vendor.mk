# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# ZCU104 board blobs: kernel.
#

# boot.img kernel: LZ4-compressed (2026-12-10: ~1/3 of the Image to read from the SD card; U-Boot decompresses)
ifneq ($(wildcard vendor/amd/zcu104/kernel/Image),)
PRODUCT_COPY_FILES += \
    vendor/amd/zcu104/kernel/Image.lz4:kernel
#    vendor/amd/zcu104/kernel/Image:kernel
endif
