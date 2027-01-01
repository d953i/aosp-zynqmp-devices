// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
package com.amd.updater;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.SystemClock;
import android.os.SystemProperties;
import android.provider.Settings;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

/** Keeps the record of the slots in the app's preferences; as a receiver it notes the running build at every start. */
public class SlotStore extends BroadcastReceiver {
    private static final String TAG = "OTAUpdate";

    @Override
    public void onReceive(Context c, Intent i) {
        if (!Intent.ACTION_BOOT_COMPLETED.equals(i.getAction())) return;
        WifiDefault.apply(c);
        Slots s = load(c);
        Log.i(TAG, "started from slot " + s.current + "; slot " + s.other() + ": " + s.state(s.other())
                + " " + s.build(s.other()));
    }

    /** The record, with the running system noted. */
    static Slots load(Context c) {
        Map<String, String> m = new HashMap<>();
        for (Map.Entry<String, ?> e : prefs(c).getAll().entrySet()) m.put(e.getKey(), String.valueOf(e.getValue()));
        Slots s = new Slots(m, SystemProperties.get("ro.boot.slot_suffix", ""));
        s.started(Build.VERSION.RELEASE_OR_PREVIEW_DISPLAY, Build.VERSION.INCREMENTAL, Build.TIME / 1000, boot(c),
                System.currentTimeMillis() - SystemClock.elapsedRealtime());
        save(c, m);
        return s;
    }

    static void installing(Context c, Update u) {
        change(c, s -> s.installing(u.android, u.version, u.timestamp, boot(c)));
    }

    static void installed(Context c) {
        change(c, s -> s.installed(boot(c)));
    }

    static void failed(Context c) {
        change(c, Slots::failed);
    }

    private interface Change {
        void on(Slots s);
    }

    private static void change(Context c, Change f) {
        Map<String, String> m = new HashMap<>();
        for (Map.Entry<String, ?> e : prefs(c).getAll().entrySet()) m.put(e.getKey(), String.valueOf(e.getValue()));
        f.on(new Slots(m, SystemProperties.get("ro.boot.slot_suffix", "")));
        save(c, m);
    }

    private static void save(Context c, Map<String, String> m) {
        SharedPreferences.Editor e = prefs(c).edit().clear();
        m.forEach(e::putString);
        e.commit();         // a restart may follow at once
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("slots", Context.MODE_PRIVATE);
    }

    private static int boot(Context c) {
        return Settings.Global.getInt(c.getContentResolver(), Settings.Global.BOOT_COUNT, 0);
    }
}
