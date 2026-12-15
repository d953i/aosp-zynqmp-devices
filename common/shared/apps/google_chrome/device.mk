# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Google Chrome as a preinstalled app (/product/app/GoogleChrome). The APK is Google's and not in git (README.md):
# without prebuilt/GoogleChrome.apk the image is built without Chrome.
#
ifneq ($(wildcard device/amd/common/shared/apps/google_chrome/prebuilt/GoogleChrome.apk),)
PRODUCT_PACKAGES += GoogleChrome
endif
