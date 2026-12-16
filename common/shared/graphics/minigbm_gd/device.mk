# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Gralloc: GloDroid minigbm AIDL allocator + stable-C mapper (*_gd). Backend gbm_mesa: buffers from Mesa gbm on the
# display card (zynqmp-dpsub via kmsro); without a Mesa GL driver (TARGET_AMD_GPU=swangle) the dmaheaps backend.
#
PRODUCT_PACKAGES += \
    android.hardware.graphics.allocator-service.minigbm_gd \
    android.hardware.graphics.allocator_gd.rc \
    android.hardware.graphics.allocator_gd.xml \
    mapper.minigbm_gd \
    mapper.minigbm_gd.xml \
    libminigbm_gralloc_gd \
    libgbm_mesa_wrapper \
    libgbm_mesa \
    dri_gbm \
    libdrm

ifeq ($(TARGET_AMD_GPU),swangle)
PRODUCT_VENDOR_PROPERTIES += vendor.gralloc.minigbm.backend=dmaheaps
else
PRODUCT_VENDOR_PROPERTIES += vendor.gralloc.minigbm.backend=gbm_mesa
# gbm_mesa allocates on this KMS card even when a PL display controller (the TRD's video mixer, ZCU104_PL=zcu104_trd)
# is a second KMS card that may probe first (patches/vendor/amd/external/minigbm/0001). A list in order of
# preference: the PL display compositor when the PL design has one (ZCU104_PL=zcu104_vcu, its DRM
# device "pl-compositor", the DPSUB then has none), else the DPSUB. The same image runs with and without the PL.
PRODUCT_VENDOR_PROPERTIES += vendor.gralloc.minigbm.kms_driver=pl-compositor,zynqmp-dpsub
endif
