/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package com.amd.rpudemo;

import android.app.Activity;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.ServiceSpecificException;
import android.os.SystemClock;
import android.text.InputType;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.amd.ui.Buttons;

import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Random;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import vendor.amd.hardware.rpu.IRpu;
import vendor.amd.hardware.rpu.RpuCoreInfo;
import vendor.amd.hardware.rpu.RpuState;

/**
 * RPU Demo: the ZynqMP's Cortex-R5F cores from an Android app, through the vendor.amd.hardware.rpu HAL.
 *
 * <ul>
 *   <li>Cores: remoteproc state and firmware, start/stop of core 0.
 *   <li>Firmware: the R5 firmware's "info" reply (version, uptime, message counters).
 *   <li>Latency: rpmsg echo round trips app -> HAL -> /dev/rpmsg0 -> R5 -> back.
 *   <li>Compute offload: primes below N counted on the R5 ("prime N", timed on the R5) and by the same Java
 *       code on an A53, alone or both at once, while a counter on the UI thread shows the UI keeps running.
 * </ul>
 */
public class MainActivity extends Activity {
    private static final String TAG = "RpuDemo";
    private static final String INSTANCE = IRpu.DESCRIPTOR + "/default";
    private static final int CORE = 0;
    private static final int PRIME_MAX_N = 100_000_000;

    private final ExecutorService mRpuExec = Executors.newSingleThreadExecutor();
    private final ExecutorService mCpuExec = Executors.newSingleThreadExecutor();
    private final Handler mMain = new Handler(Looper.getMainLooper());
    private volatile IRpu mRpu;

    private TextView mCores;
    private TextView mInfo;
    private TextView mPing;
    private TextView mR5Result;
    private TextView mA53Result;
    private TextView mHeartbeat;
    private EditText mN;
    private long mBeats;
    private long mBeatStart;

    private final Runnable mBeat = new Runnable() {
        @Override
        public void run() {
            mBeats++;
            long sec = (SystemClock.uptimeMillis() - mBeatStart) / 1000;
            mHeartbeat.setText("UI thread: " + mBeats + " ticks in " + sec + " s (one per 50 ms when responsive)");
            mMain.postDelayed(this, 50);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(buildUi());
        refreshCores();
        info();
    }

    @Override
    protected void onResume() {
        super.onResume();
        mBeats = 0;
        mBeatStart = SystemClock.uptimeMillis();
        mMain.post(mBeat);
    }

    @Override
    protected void onPause() {
        mMain.removeCallbacks(mBeat);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        mRpuExec.shutdownNow();
        mCpuExec.shutdownNow();
        super.onDestroy();
    }

    // ---- UI ----

    /*
     * One page on a 1280x720 (160 dpi) display, no scrolling (2026-12-16): no action bar (the heading names the
     * app), heading + UI heartbeat on top, then two columns: cores / firmware / latency on the left, the compute
     * offload on the right. Standard text sizes with room left for a larger system font size; the ScrollView only
     * takes over beyond that or in smaller windows (split screen).
     */
    private View buildUi() {
        if (getActionBar() != null) getActionBar().hide();

        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(20);
        page.setPadding(pad, dp(8), pad, dp(8));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(LinearLayout.HORIZONTAL);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.addView(text("Cortex-R5F real-time cores", 22, true));
        // Off 2026-12-18: the board from the build (ZCU104, KV260)
        //TextView sub = text("AMD Zynq UltraScale+ MPSoC (ZCU104)\nLinux remoteproc + rpmsg, vendor.amd.hardware.rpu HAL",
        //        14, false);
        TextView sub = text("AMD Zynq UltraScale+ MPSoC (" + android.os.Build.DEVICE.toUpperCase(java.util.Locale.ROOT)
                + ")\nLinux remoteproc + rpmsg, vendor.amd.hardware.rpu HAL", 14, false);
        sub.setGravity(Gravity.END);
        head.addView(sub, new LinearLayout.LayoutParams(0, -2, 1));
        page.addView(head);
        mHeartbeat = text("", 14, false);
        page.addView(mHeartbeat);

        LinearLayout left = column();
        left.addView(section("Cores"));
        left.addView(row(button("Refresh", v -> refreshCores()),
                button("Start core 0", v -> startCore()),
                button("Stop core 0", v -> stopCore())));
        mCores = mono();
        left.addView(mCores);

        left.addView(section("Firmware"));
        left.addView(row(button("Info", v -> info())));
        mInfo = mono();
        left.addView(mInfo);

        left.addView(section("Messaging latency (rpmsg echo)"));
        left.addView(row(button("Ping 200 x 64 B", v -> ping(200, 64)),
                button("Ping 200 x 496 B", v -> ping(200, IRpu.MAX_MESSAGE_SIZE))));
        mPing = mono();
        left.addView(mPing);

        LinearLayout right = column();
        right.addView(section("Compute offload: count primes below N"));
        mN = new EditText(this);
        mN.setInputType(InputType.TYPE_CLASS_NUMBER);
        // ~0.9 s on the R5, ~0.15 s on an A53 (board 2026-12-13); the cost grows as N^1.5
        mN.setText("200000");
        mN.setHint("up to 100000000");
        LinearLayout nRow = row(text("N =", 14, false));
        nRow.setGravity(Gravity.CENTER_VERTICAL);
        nRow.addView(mN, new LinearLayout.LayoutParams(dp(220), -2));
        right.addView(nRow);
        right.addView(row(button("Run on R5", v -> runR5()),
                button("Run on A53", v -> runA53()),
                button("Run both at once", v -> {
                    runR5();
                    runA53();
                })));
        mR5Result = mono();
        mA53Result = mono();
        right.addView(mR5Result);
        right.addView(mA53Result);
        TextView note = text("Same algorithm on both (trial division by odd numbers). The R5 runs it in bare-metal "
                + "firmware at ~500 MHz; the A53 runs ART-compiled Java at up to 1.33 GHz. While the R5 works, "
                + "all four A53 cores stay free for Android.", 13, false);
        note.setPadding(0, dp(12), 0, 0);
        right.addView(note);

        LinearLayout cols = new LinearLayout(this);
        cols.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
        lp.setMarginEnd(dp(32));
        cols.addView(left, lp);
        cols.addView(right, new LinearLayout.LayoutParams(0, -2, 1));
        page.addView(cols);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(page);
        // edge to edge (SDK 35+): keep clear of the status bar, the taskbar / navigation buttons and cutouts
        scroll.setOnApplyWindowInsetsListener((v, in) -> {
            Insets i = Insets.max(in.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars()),
                    in.getInsets(WindowInsets.Type.displayCutout()));
            v.setPadding(i.left, i.top, i.right, i.bottom);
            return WindowInsets.CONSUMED;
        });
        return scroll;
    }

    private LinearLayout column() {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        return c;
    }

    private TextView text(String s, int sp, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(2), 0, dp(2));
        return t;
    }

    private TextView section(String s) {
        TextView t = text(s, 18, true);
        t.setPadding(0, dp(10), 0, dp(2));
        return t;
    }

    private TextView mono() {
        TextView t = text("", 14, false);
        t.setTypeface(Typeface.MONOSPACE);
        return t;
    }

    private Button button(String s, View.OnClickListener l) {
        return Buttons.create(this, s, Buttons.NORMAL, l);
    }

    private LinearLayout row(View... views) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        for (View v : views) {
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-2, -2);
            p.setMargins(0, dp(4), dp(8), dp(4));
            r.addView(v, p);
        }
        return r;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private void show(TextView t, String s) {
        mMain.post(() -> t.setText(s));
    }

    // ---- HAL calls (on mRpuExec, one at a time) ----

    private interface RpuJob {
        String run(IRpu rpu) throws RemoteException;
    }

    private void onRpu(TextView out, String busy, RpuJob job) {
        out.setText(busy);
        mRpuExec.execute(() -> {
            String result;
            try {
                result = job.run(rpu());
            } catch (ServiceSpecificException e) {
                result = "HAL error " + e.errorCode + ": " + e.getMessage();
            } catch (RemoteException | RuntimeException e) {
                Log.w(TAG, "HAL call failed", e);
                result = "failed: " + e;
            }
            show(out, result);
        });
    }

    private IRpu rpu() throws RemoteException {
        if (mRpu == null) {
            IBinder b = ServiceManager.waitForDeclaredService(INSTANCE);
            if (b == null) throw new RemoteException(INSTANCE + " not available");
            mRpu = IRpu.Stub.asInterface(b);
        }
        return mRpu;
    }

    private static String stateName(int s) {
        switch (s) {
            case RpuState.OFFLINE: return "offline";
            case RpuState.RUNNING: return "running";
            case RpuState.SUSPENDED: return "suspended";
            case RpuState.CRASHED: return "crashed";
            case RpuState.ATTACHED: return "attached";
            case RpuState.DETACHED: return "detached";
            case RpuState.DELETED: return "deleted";
            default: return "unknown";
        }
    }

    private void refreshCores() {
        onRpu(mCores, "...", rpu -> {
            StringBuilder sb = new StringBuilder();
            int n = rpu.getCoreCount();
            for (int i = 0; i < n; i++) {
                RpuCoreInfo c = rpu.getCoreInfo(i);
                sb.append(String.format("core %d  %-13s %-8s %s%s%n", i, c.name, stateName(c.state),
                        c.firmware == null || c.firmware.isEmpty() ? "-" : c.firmware,
                        c.endpointAvailable ? "  rpmsg" : ""));
            }
            return n == 0 ? "no R5 cores (kernel without remoteproc?)" : sb.toString().trim();
        });
    }

    private void startCore() {
        onRpu(mCores, "starting core 0 ...", rpu -> {
            rpu.start(CORE, "");
            return "core 0 started";
        });
        refreshCores();
    }

    private void stopCore() {
        onRpu(mCores, "stopping core 0 ...", rpu -> {
            rpu.stop(CORE);
            return "core 0 stopped";
        });
        refreshCores();
    }

    private void info() {
        onRpu(mInfo, "...", rpu -> new String(
                rpu.transact(CORE, "info".getBytes(StandardCharsets.US_ASCII), 3000), StandardCharsets.US_ASCII));
    }

    private void ping(int count, int size) {
        onRpu(mPing, "pinging ...", rpu -> {
            Random rnd = new Random();
            byte[] req = new byte[size];
            long min = Long.MAX_VALUE, max = 0, sum = 0;
            long t0 = SystemClock.elapsedRealtimeNanos();
            for (int i = 0; i < count; i++) {
                rnd.nextBytes(req);
                req[0] = '#';  // never "info" / "prime "
                long t = SystemClock.elapsedRealtimeNanos();
                byte[] reply = rpu.transact(CORE, req, 1000);
                long us = (SystemClock.elapsedRealtimeNanos() - t) / 1000;
                if (!Arrays.equals(req, reply)) return "message " + i + ": reply differs";
                min = Math.min(min, us);
                max = Math.max(max, us);
                sum += us;
            }
            long totalMs = (SystemClock.elapsedRealtimeNanos() - t0) / 1_000_000;
            return String.format("%d x %d B echoed in %d ms%nround trip: min %d us, avg %d us, max %d us",
                    count, size, totalMs, min, sum / count, max);
        });
    }

    private int readN() {
        try {
            long n = Long.parseLong(mN.getText().toString().trim());
            return (int) Math.max(2, Math.min(PRIME_MAX_N, n));
        } catch (NumberFormatException e) {
            return 200_000;
        }
    }

    private void runR5() {
        final int n = readN();
        onRpu(mR5Result, "R5:  counting primes below " + n + " ...", rpu -> {
            long t = SystemClock.elapsedRealtime();
            byte[] reply = rpu.transact(CORE, ("prime " + n).getBytes(StandardCharsets.US_ASCII), 120_000);
            long rtMs = SystemClock.elapsedRealtime() - t;
            String s = new String(reply, StandardCharsets.US_ASCII);
            long primes = field(s, "primes="), us = field(s, "us=");
            if (primes < 0 || us < 0) return "R5:  " + s;
            return String.format("R5:  %d primes below %d in %.1f ms on the R5 (round trip %d ms)", primes, n,
                    us / 1000.0, rtMs);
        });
    }

    private void runA53() {
        final int n = readN();
        mA53Result.setText("A53: counting primes below " + n + " ...");
        mCpuExec.execute(() -> {
            long t = SystemClock.elapsedRealtimeNanos();
            int primes = countPrimes(n);
            double ms = (SystemClock.elapsedRealtimeNanos() - t) / 1e6;
            show(mA53Result, String.format("A53: %d primes below %d in %.1f ms (Java, app thread)", primes, n, ms));
        });
    }

    /** The R5 firmware's algorithm (rpu_service.c count_primes). */
    static int countPrimes(int n) {
        int count = n > 2 ? 1 : 0;
        for (int i = 3; i < n; i += 2) {
            int d;
            for (d = 3; d * d <= i; d += 2) {
                if (i % d == 0) break;
            }
            if (d * d > i) count++;
        }
        return count;
    }

    private static long field(String s, String key) {
        int i = s.indexOf(key);
        if (i < 0) return -1;
        int j = i + key.length(), k = j;
        while (k < s.length() && Character.isDigit(s.charAt(k))) k++;
        try {
            return Long.parseLong(s.substring(j, k));
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}
