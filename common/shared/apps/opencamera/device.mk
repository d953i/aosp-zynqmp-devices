# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Open Camera (net.sourceforge.opencamera, GPL-3.0) as a preinstalled app (/product/app/OpenCamera): photo and video
# with the cameras the external camera HAL offers (the PL camera pipelines' video nodes, USB cameras). Source from the
# manifest (vendor/amd/external/opencamera, release v1.57), its Android.bp from
# patches/vendor/amd/external/opencamera (a17_3_prep_device.sh). 2026-12-17.
#
ifneq ($(wildcard vendor/amd/external/opencamera/Android.bp),)
PRODUCT_PACKAGES += OpenCamera
endif
