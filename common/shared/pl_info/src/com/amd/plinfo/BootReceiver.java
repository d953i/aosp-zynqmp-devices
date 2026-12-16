/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 *
 * At boot: device name (Settings > About, also Bluetooth / Wi-Fi Direct) = model + the PL design the boot firmware
 * loaded + its bitstream's build time, from ro.boot.amd_pl ("trd,2021-01-19,14:58", U-Boot of a17_5_bootfw_zcu104.sh):
 * "ZCU104 · Bitstream: TRD, built 2021-01-19 14:58". Boot firmware without a bitstream ("generic"): "ZCU104 · No
 * bitstream"; an older boot firmware (no ro.boot.amd_pl): the model only.
 * A name the user set (not the model, not model + " · ...") stays.
 */
package com.amd.plinfo;

import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.SystemProperties;
import android.provider.Settings;
import android.util.Log;

import java.util.Locale;

public class BootReceiver extends BroadcastReceiver {
    private static final String TAG = "PlInfo";
    private static final String SEP = " · ";

    @Override
    public void onReceive(Context context, Intent intent) {
        String pl = SystemProperties.get("ro.boot.amd_pl", "");
        // "ZCU104 · Bitstream: TRD, built 2021-01-19 14:58"; "ZCU104 · No bitstream" (boot firmware without one)
        StringBuilder name = new StringBuilder(Build.MODEL);
        String[] f = pl.split(",");
        if (f[0].equals("generic")) {
            name.append(SEP).append("No bitstream");
        } else if (!pl.isEmpty()) {
            name.append(SEP).append("Bitstream: ").append(f[0].toUpperCase(Locale.US));
            if (f.length >= 3) name.append(", built ").append(f[1]).append(' ').append(f[2]);
        }
        ContentResolver cr = context.getContentResolver();
        String cur = Settings.Global.getString(cr, Settings.Global.DEVICE_NAME);
        if (cur != null && !cur.equals(Build.MODEL) && !cur.startsWith(Build.MODEL + SEP)) {
            Log.i(TAG, "device name \"" + cur + "\" set by the user, kept (PL " + pl + ")");
            return;
        }
        if (!name.toString().equals(cur)) {
            Settings.Global.putString(cr, Settings.Global.DEVICE_NAME, name.toString());
            Log.i(TAG, "device name: " + name);
        }
    }
}
