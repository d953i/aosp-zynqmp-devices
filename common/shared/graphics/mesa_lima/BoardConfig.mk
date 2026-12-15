# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Mesa lima (Mali-400 MP2) built by GloDroid's aospext from AOSP 17 external/mesa3d (25.3; its Android.bp is
# Vulkan only). aospext lives in vendor/amd/external/aospext (local_manifests/amd_zynqmp.xml); GloDroid's
# PinePhone lima/EGL patches are applied by a17_3_prep_device.sh. lima implies kmsro (render-only GPU -> KMS
# display driver; Mesa 25.3 knows zynqmp-dpsub). Needs meson >= 1.4 + python3 mako on the build host.
#
BOARD_BUILD_AOSPEXT_MESA3D := true
BOARD_MESA3D_SRC_DIR := external/mesa3d
BOARD_MESA3D_GALLIUM_DRIVERS := lima
BOARD_SEPOLICY_DIRS += device/amd/common/shared/graphics/mesa_lima/sepolicy
