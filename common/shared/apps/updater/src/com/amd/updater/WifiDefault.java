// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
package com.amd.updater;

import android.content.Context;
import android.content.SharedPreferences;
import android.provider.Settings;
import android.util.Log;

/**
 * Once after an update from a system without Wi-Fi: Wi-Fi also connects while Ethernet is up. Android does not ask for Wi-Fi
 * then (a network picked in Settings does nothing); new installations have def_enable_wifi_always_requested from the overlay,
 * updated ones keep the 0 of their settings database.
 */
final class WifiDefault {
    private WifiDefault() {}

    static void apply(Context c) {
        SharedPreferences p = c.getSharedPreferences("wifi", Context.MODE_PRIVATE);
        if (p.getBoolean("always_requested", false)) return;
        if (Settings.Global.getInt(c.getContentResolver(), Settings.Global.WIFI_ALWAYS_REQUESTED, 0) == 0) {
            Settings.Global.putInt(c.getContentResolver(), Settings.Global.WIFI_ALWAYS_REQUESTED, 1);
            Log.i("OTAUpdate", "Wi-Fi connects next to Ethernet from now on");
        }
        p.edit().putBoolean("always_requested", true).apply();
    }
}
