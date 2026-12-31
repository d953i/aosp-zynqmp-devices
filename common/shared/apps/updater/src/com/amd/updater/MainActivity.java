/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 *
 * OTA client: shows what is in the slots a and b, asks the OTA server for a newer one for this product and PL design, and has
 * update_engine stream it into the other slot. The running system stays usable meanwhile; the new one starts with the
 * next restart, and U-Boot goes back to the old slot if it does not boot.
 * update_engine keeps the state: the app can be closed during an update and shows the progress again when reopened.
 */
package com.amd.updater;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.TypedArray;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.PowerManager;
import android.os.SystemProperties;
import android.os.UpdateEngine;
import android.os.UpdateEngineCallback;
import android.text.InputType;
import android.text.format.DateFormat;
import android.text.format.Formatter;
import android.util.Log;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import com.amd.ui.Buttons;

import java.util.Date;

public class MainActivity extends Activity {
    private static final String TAG = "OTAUpdate";
    private static final String SERVER = "server";
    private static final String LOCAL_NETWORK = "android.permission.ACCESS_LOCAL_NETWORK";

    private final UpdateEngine mEngine = new UpdateEngine();
    private SharedPreferences mPrefs;
    private TextView mState, mDetails;
    private LinearLayout mSlots;
    private ProgressBar mProgress;
    private Button mCheck, mInstall, mCancel, mRestart, mServer;
    private Update mUpdate;                 // a newer build the server has
    private int mStatus = -1;               // of update_engine; -1 until it reported
    private boolean mChecking;
    private String mMessage = "";           // result of the last check or update

    private final UpdateEngineCallback mCallback = new UpdateEngineCallback() {
        @Override
        public void onStatusUpdate(int status, float percent) {
            if (status != mStatus) Log.i(TAG, "update_engine status " + status);
            boolean first = mStatus < 0;
            boolean change = status != mStatus;
            mStatus = status;
            if (status == UpdateEngine.UpdateStatusConstants.UPDATED_NEED_REBOOT) {
                if (change) SlotStore.installed(MainActivity.this);
            } else if (first && status == UpdateEngine.UpdateStatusConstants.IDLE) {
                SlotStore.failed(MainActivity.this);        // an update that ended while the app was closed
            }
            if (change) showSlots();
            mProgress.setProgress((int) (percent * 1000));
            show();
            if (first && status == UpdateEngine.UpdateStatusConstants.IDLE) check();
        }

        @Override
        public void onPayloadApplicationComplete(int error) {
            Log.i(TAG, "update finished, error code " + error);
            if (error == UpdateEngine.ErrorCodeConstants.SUCCESS) {
                SlotStore.installed(MainActivity.this);
            } else {
                mMessage = errorText(error);
                SlotStore.failed(MainActivity.this);
            }
            showSlots();
            show();
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        mPrefs = getSharedPreferences("updater", MODE_PRIVATE);
        int pad = (int) (24 * getResources().getDisplayMetrics().density);
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setPadding(pad, pad, pad, pad);
        text(l, 20).setText(Build.MODEL + ", Android " + Build.VERSION.RELEASE_OR_PREVIEW_DISPLAY);
        text(l, 14).setText("Product " + Build.PRODUCT + ", bitstream " + pl());
        mSlots = new LinearLayout(this);
        mSlots.setPadding(0, pad / 2, 0, 0);
        l.addView(mSlots);
        mState = text(l, 18);
        mState.setPadding(0, pad, 0, 0);
        mDetails = text(l, 14);
        mProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        mProgress.setMax(1000);
        l.addView(mProgress);
        LinearLayout buttons = new LinearLayout(this);
        buttons.setPadding(0, pad, 0, 0);
        l.addView(buttons);
        mInstall = button(buttons, "Install", Buttons.MAIN, v -> install());
        mCancel = button(buttons, "Cancel", Buttons.NORMAL, v -> mEngine.cancel());
        mRestart = button(buttons, "Restart now", Buttons.MAIN,
                v -> getSystemService(PowerManager.class).reboot(null));
        mCheck = button(buttons, "Check for updates", Buttons.MAIN, v -> check());
        mServer = button(buttons, "Server address", Buttons.NORMAL, v -> askServer());
        ScrollView s = new ScrollView(this);
        s.addView(l);
        s.setOnApplyWindowInsetsListener((v, in) -> {
            android.graphics.Insets b = in.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.ime());
            v.setPadding(b.left, b.top, b.right, b.bottom);
            return WindowInsets.CONSUMED;
        });
        setContentView(s);
        showSlots();
        show();
        // with a handler: without one the callbacks come on a binder thread, which may not touch the views
        if (!mEngine.bind(mCallback, getMainThreadHandler())) {
            mMessage = "The update service does not answer.";
            show();
        }
    }

    @Override
    protected void onDestroy() {
        mEngine.unbind();
        super.onDestroy();
    }

    /** Both slots side by side, a frame in the accent colour around the running one. */
    private void showSlots() {
        Slots s = SlotStore.load(this);
        mSlots.removeAllViews();
        if (s.current.isEmpty()) {
            text(mSlots, 14).setText("Build " + Build.VERSION.INCREMENTAL + " of " + date(Build.TIME / 1000));
            return;
        }
        float dp = getResources().getDisplayMetrics().density;
        TypedArray c = obtainStyledAttributes(new int[] {android.R.attr.colorAccent, android.R.attr.textColorSecondary});
        for (String slot : new String[] {"a", "b"}) {
            boolean runs = slot.equals(s.current);
            LinearLayout box = new LinearLayout(this);
            box.setOrientation(LinearLayout.VERTICAL);
            int pad = (int) (12 * dp);
            box.setPadding(pad, pad, pad, pad);
            GradientDrawable frame = new GradientDrawable();
            frame.setCornerRadius(8 * dp);
            frame.setStroke((int) ((runs ? 2 : 1) * dp), c.getColor(runs ? 0 : 1, 0xff808080));
            box.setBackground(frame);
            TextView title = text(box, 16);
            title.setText("Slot " + slot + (runs ? " (current)" : ""));
            title.setTypeface(Typeface.DEFAULT_BOLD);
            if (!s.android(slot).isEmpty()) text(box, 14).setText("Android " + s.android(slot));
            String build = s.build(slot);
            text(box, 14).setText(build.isEmpty() ? "No build known" : "Build " + build);
            if (s.time(slot) != 0) text(box, 14).setText("Made " + date(s.time(slot)));
            text(box, 14).setText(slotState(s, slot, runs));
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1);
            if (slot.equals("a")) p.setMarginEnd((int) (12 * dp));
            mSlots.addView(box, p);
        }
        c.recycle();
    }

    private String slotState(Slots s, String slot, boolean runs) {
        if (runs) return "Running" + (s.seen(slot) == 0 ? "" : " since " + date(s.seen(slot) / 1000));
        switch (s.state(slot)) {
            case Slots.STARTED:
                return "Not running" + (s.seen(slot) == 0 ? "" : ", last started " + date(s.seen(slot) / 1000));
            case Slots.EMPTY: return "Nothing installed yet";
            case Slots.INSTALLING: return "Update is being installed";
            case Slots.READY: return "Installed, starts with the next restart";
            case Slots.INCOMPLETE: return "The update did not finish";
            case Slots.NOT_STARTED: return "Did not start, the board went back to slot " + s.current;
            default: return "Not running";
        }
    }

    private TextView text(LinearLayout l, int sp) {
        TextView t = new TextView(this);
        t.setTextSize(sp);
        l.addView(t);
        return t;
    }

    private Button button(LinearLayout l, String label, int kind, View.OnClickListener c) {
        Button b = Buttons.create(this, label, kind, c);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT);
        p.setMarginEnd((int) (8 * getResources().getDisplayMetrics().density));
        l.addView(b, p);
        return b;
    }

    /** The PL design the boot firmware loaded (ro.boot.amd_pl "design,date,time"); "none" without a bitstream. */
    private static String pl() {
        String d = SystemProperties.get("ro.boot.amd_pl", "").split(",")[0];
        return d.isEmpty() || d.equals("generic") ? "none" : d;
    }

    private String server() {
        return mPrefs.getString(SERVER, getString(R.string.config_ota_server)).trim();
    }

    private String date(long seconds) {
        Date d = new Date(seconds * 1000);
        return DateFormat.getMediumDateFormat(this).format(d) + " " + DateFormat.getTimeFormat(this).format(d);
    }

    private void askServer() {
        EditText e = new EditText(this);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        e.setHint("http://192.168.1.10:8090");
        e.setText(server());
        int side = (int) (20 * getResources().getDisplayMetrics().density);     // in line with the title
        new AlertDialog.Builder(this).setTitle("OTA server").setView(e, side, 0, side, 0)
                .setPositiveButton(android.R.string.ok, (d, w) -> {
                    mPrefs.edit().putString(SERVER, e.getText().toString().trim()).apply();
                    check();
                })
                .setNeutralButton("Default", (d, w) -> {
                    mPrefs.edit().remove(SERVER).apply();
                    check();
                })
                .setNegativeButton(android.R.string.cancel, null).show();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        if (results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED) {
            check();
        } else {
            mMessage = "Without access to the local network the app cannot reach the OTA server.";
            show();
        }
    }

    private void check() {
        if (mChecking) return;
        String server = server();
        if (PackageUrl.repo(server) == null
                && checkSelfPermission(LOCAL_NETWORK) != PackageManager.PERMISSION_GRANTED) {  // the user took it away
            requestPermissions(new String[] {LOCAL_NETWORK}, 1);
            return;
        }
        mUpdate = null;
        if (!server.startsWith("http://") && !server.startsWith("https://")) {
            mMessage = server.isEmpty() ? "Enter the address of the OTA server."
                    : "The server address must start with http:// or https://";
            show();
            return;
        }
        mChecking = true;
        mMessage = "";
        show();
        new Thread(() -> {
            Update found = null;
            String msg;
            try {
                Update u = Update.fetch(server, Build.PRODUCT, pl());
                if (u == null) {
                    msg = "The server has no updates for this board and bitstream.";
                } else if (u.timestamp <= Build.TIME / 1000) {      // update_engine refuses older builds
                    msg = "Up to date.";
                } else {
                    found = u;
                    msg = "";
                }
                Log.i(TAG, "server " + server + ": " + (u == null ? "nothing" : u.version) + " " + msg);
            } catch (Exception e) {
                Log.w(TAG, "check failed: " + server, e);
                msg = "Could not ask the server: " + e.getMessage();
            }
            Update f = found;
            String m = msg;
            runOnUiThread(() -> {
                mChecking = false;
                mUpdate = f;
                mMessage = m;
                show();
            });
        }, "check").start();
    }

    private void install() {
        Update u = mUpdate;
        if (u == null) return;
        mMessage = "";
        Log.i(TAG, "install " + u.url + " offset " + u.payloadOffset + " size " + u.payloadSize);
        SlotStore.installing(this, u);
        try {
            mEngine.applyPayload(u.url, u.payloadOffset, u.payloadSize, u.properties);
        } catch (RuntimeException e) {
            Log.w(TAG, "applyPayload", e);
            mMessage = "The update did not start: " + e.getMessage();
            SlotStore.failed(this);
        }
        showSlots();
        show();
    }

    private void show() {
        boolean idle = mStatus == UpdateEngine.UpdateStatusConstants.IDLE;
        boolean done = mStatus == UpdateEngine.UpdateStatusConstants.UPDATED_NEED_REBOOT;
        boolean busy = mStatus >= 0 && !idle && !done;
        String s;
        switch (mStatus) {
            case UpdateEngine.UpdateStatusConstants.DOWNLOADING: s = "Installing"; break;
            case UpdateEngine.UpdateStatusConstants.VERIFYING: s = "Checking the installed update"; break;
            case UpdateEngine.UpdateStatusConstants.FINALIZING: s = "Finishing"; break;
            case UpdateEngine.UpdateStatusConstants.UPDATED_NEED_REBOOT:
                s = "Update installed. It starts with the next restart."; break;
            default:
                s = busy ? "Working" : mChecking ? "Asking the server" : mUpdate != null
                        ? "Update " + mUpdate.version + " available" : mMessage;
        }
        if (busy) s += ": " + mProgress.getProgress() / 10 + " %";
        mState.setText(s);
        StringBuilder d = new StringBuilder();
        if (mUpdate != null && !done) {
            if (!mUpdate.android.isEmpty()) d.append("Android ").append(mUpdate.android).append(", ");
            d.append(date(mUpdate.timestamp)).append(", ")
                    .append(Formatter.formatShortFileSize(this, mUpdate.payloadSize));
            if (!mUpdate.notes.isEmpty()) d.append('\n').append(mUpdate.notes);
            if (!mMessage.isEmpty()) d.append("\n\n").append(mMessage);
        }
        mDetails.setText(d);
        mProgress.setVisibility(busy ? View.VISIBLE : View.GONE);
        mInstall.setVisibility(idle && mUpdate != null ? View.VISIBLE : View.GONE);
        mCancel.setVisibility(busy ? View.VISIBLE : View.GONE);
        mRestart.setVisibility(done ? View.VISIBLE : View.GONE);
        mCheck.setVisibility(idle ? View.VISIBLE : View.GONE);
        if (idle) Buttons.style(mCheck, mUpdate == null ? Buttons.MAIN : Buttons.NORMAL);      // "Install" is the main one
        mCheck.setEnabled(!mChecking);
        mServer.setVisibility(idle ? View.VISIBLE : View.GONE);
    }

    private static String errorText(int e) {
        switch (e) {
            case UpdateEngine.ErrorCodeConstants.DOWNLOAD_TRANSFER_ERROR:
                return "The download stopped: server or network not reachable.";
            case UpdateEngine.ErrorCodeConstants.PAYLOAD_HASH_MISMATCH_ERROR:
            case UpdateEngine.ErrorCodeConstants.PAYLOAD_SIZE_MISMATCH_ERROR:
            case UpdateEngine.ErrorCodeConstants.DOWNLOAD_PAYLOAD_VERIFICATION_ERROR:
            case 26:        // kDownloadMetadataSignatureMismatch: another key
                return "The package is damaged or not signed for this device (error " + e + ").";
            case UpdateEngine.ErrorCodeConstants.PAYLOAD_TIMESTAMP_ERROR:
                return "The package is older than the running build.";
            case UpdateEngine.ErrorCodeConstants.NOT_ENOUGH_SPACE:
                return "Not enough space for the update.";
            case 48:        // kUserCanceled (system/update_engine/common/error_code.h)
                return "Update cancelled.";
            default:
                return "The update failed (error " + e + "). The running system is unchanged.";
        }
    }
}