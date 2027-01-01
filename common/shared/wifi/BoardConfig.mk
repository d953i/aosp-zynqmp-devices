# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# Wi-Fi with a USB adapter: supplicant and hostapd on nl80211, the HAL library, sepolicy. See device.mk.
#
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_HOSTAPD_DRIVER := NL80211
# "emulator" = libwifi-hal-emu of device/generic/goldfish: AOSP's only HAL library without vendor commands. It works with
# every mac80211 driver (there: mac80211_hwsim). Without a library the HAL service cannot start.
BOARD_WLAN_DEVICE := emulator
# Off 2026-12-31: answers every driver command with OK, also COUNTRY, without doing it: the kernel stayed in the world domain and a
# 5 GHz hotspot did not start. Without it the country works; setSuspendModeEnabled is an error in the log, without effect.
#BOARD_WPA_SUPPLICANT_PRIVATE_LIB := //device/generic/goldfish/wifi/wpa_supplicant_8_lib:lib_driver_cmd_simulated
# One firmware for station and access point
WIFI_DRIVER_FW_PATH_PARAM := "/dev/null"
WIFI_DRIVER_FW_PATH_STA := "/dev/null"
WIFI_DRIVER_FW_PATH_AP := "/dev/null"

BOARD_SEPOLICY_DIRS += device/amd/common/shared/wifi/sepolicy
