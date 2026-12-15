# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Google Chrome, preinstalled in /product/app/GoogleChrome. Android.mk (not Android.bp) because the APK is optional:
# it is not in git (README.md), and the module exists only when prebuilt/GoogleChrome.apk does.
LOCAL_PATH := $(call my-dir)

ifneq ($(wildcard $(LOCAL_PATH)/prebuilt/GoogleChrome.apk),)
include $(CLEAR_VARS)
LOCAL_MODULE := GoogleChrome
LOCAL_MODULE_TAGS := optional
LOCAL_MODULE_CLASS := APPS
LOCAL_MODULE_SUFFIX := $(COMMON_ANDROID_PACKAGE_SUFFIX)
LOCAL_SRC_FILES := prebuilt/GoogleChrome.apk
# Google's signature stays (v3): updates of the same package must match it
LOCAL_CERTIFICATE := PRESIGNED
LOCAL_PRODUCT_MODULE := true
# large, and ART compiles it on the device anyway
LOCAL_DEX_PREOPT := false
# androidx.window, optional in its manifest (uses-library required=false)
LOCAL_OPTIONAL_USES_LIBRARIES := androidx.window.extensions androidx.window.sidecar
include $(BUILD_PREBUILT)
endif
