# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Codec2 V4L2 service for the ZynqMP VCU H.264 encoder (allegro-dvt, /dev/video*): inherited by device/amd/zcu104
# when the build has a VCU PL design (ZCU104_PL=zcu104_vcu, scripts/zcu104_pl.conf; a17_4 writes
# vendor/amd/zcu104/kernel/pl.mk).
# Components from external/v4l2_codec2, our AIDL service around them (service.cpp: the HIDL service of
# v4l2_codec2 is not allowed at VINTF target level 202604).
#

PRODUCT_SOONG_NAMESPACES += \
    external/v4l2_codec2 \
    device/amd/common/shared/media/codec2_v4l2

PRODUCT_PACKAGES += \
    android.hardware.media.c2-service-v4l2 \
    libc2plugin_store

# userdebug/eng: V4L2 tools to test the encoder without the framework (v4l2-ctl --stream-out-mmap ...)
PRODUCT_PACKAGES_DEBUG += \
    v4l2-ctl \
    v4l2-compliance

# userdebug/eng: test of the PL RGBA -> NV12 engine (/dev/rgba2nv12) without the encoder (as root: r2n_test 1280 720)
PRODUCT_PACKAGES_DEBUG += \
    r2n_test

# userdebug/eng: MediaCodec decode of a file to I420, to check the VCU decoder components (c2.vcu.*) against a
# reference (c2dec_test in.mp4 out.yuv c2.vcu.avc.decoder), and AMD's own decoder test (ctrlsw_decoder, as root on
# /dev/allegroDecodeIP, from vendor/amd/external/vcu-ctrl-sw)
PRODUCT_PACKAGES_DEBUG += \
    c2dec_test \
    ctrlsw_decoder

PRODUCT_COPY_FILES += \
    device/amd/common/shared/media/codec2_v4l2/media_codecs_v4l2_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml

# v4l2_codec2 settings (README); the concurrent instances match media_codecs_v4l2_c2.xml
PRODUCT_VENDOR_PROPERTIES += \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=2 \
    ro.vendor.v4l2_codec2.encode_concurrent_instances=2

# Codec2 pool mask: BLOB (bit 19) for linear blocks, as the README's "BLOB is chosen" (0xfc0000). The encoder's
# bitstream buffers then come from gralloc with the video-encoder usage, which minigbm (gbm_mesa) allocates
# contiguous (scanout/CMA): the VCU has no IOMMU and allegro-dvt uses videobuf2-dma-contig.
PRODUCT_VENDOR_PROPERTIES += \
    debug.stagefright.c2-poolmask=0xfc0000

# RGB(A) encoder input (screenrecord/scrcpy mirror display) to NV12 on the GPU (patches/external/v4l2_codec2/0002,
# GpuYuvConverter): verified on the ZCU104 2026-12-12 at 1280x720 - frames match the CPU path (PSNR 46 dB, SSIM
# 0.9965), ~5.8 ms of Mali-400 time per frame, codec service CPU 3.3 -> 1.5 s per 8 s recording. 0: the CPU path.
PRODUCT_VENDOR_PROPERTIES += \
    vendor.v4l2_codec2.gpu_convert=1
# With the rgba2nv12 engine in the PL (zcu104_vcu) (/dev/rgba2nv12, patches/external/v4l2_codec2/0003 PlYuvConverter)
# the conversion runs there first, the GPU path is the fallback. vendor.v4l2_codec2.pl_convert=0 turns it off
# (default on when the device exists).
