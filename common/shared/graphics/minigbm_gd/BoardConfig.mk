# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# GloDroid minigbm (vendor/amd/external/minigbm: AOSP minigbm at GloDroid's pin + GloDroid patches, built by
# aospext as *_gd). Its gbm_mesa backend links Mesa's libgbm, so Mesa gbm is built even without a GL driver.
#
BOARD_BUILD_AOSPEXT_MINIGBM := true
BOARD_MINIGBM_SRC_DIR := vendor/amd/external/minigbm
BOARD_BUILD_AOSPEXT_MESA3D := true
BOARD_MESA3D_SRC_DIR := external/mesa3d
BOARD_MESA3D_BUILD_LIBGBM := true
BOARD_SEPOLICY_DIRS += device/amd/common/shared/graphics/minigbm_gd/sepolicy
