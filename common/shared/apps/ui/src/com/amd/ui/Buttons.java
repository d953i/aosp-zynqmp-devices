/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package com.amd.ui;

import android.content.Context;
import android.content.res.ColorStateList;
import android.content.res.TypedArray;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;

/** Round buttons in the colours of the system (they follow the wallpaper), light or dark as the activity's theme. */
public final class Buttons {
    /** MAIN: the one thing to do on this screen. NORMAL: everything else. */
    public static final int MAIN = 0, NORMAL = 1;

    private static final int[][] STATES = {{-android.R.attr.state_enabled}, {}};
    private static final int[][] FOCUS = {{android.R.attr.state_focused}, {}};

    private Buttons() {}

    public static Button create(Context c, String label, int kind, View.OnClickListener l) {
        Button b = new Button(c);
        b.setText(label);
        b.setOnClickListener(l);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        b.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        b.setGravity(Gravity.CENTER);
        b.setSingleLine();
        b.setStateListAnimator(null);       // no shadow
        b.setElevation(0);
        b.setMinWidth(dp(c, 88));
        b.setMinimumWidth(dp(c, 88));
        b.setMinHeight(dp(c, 40));
        b.setMinimumHeight(dp(c, 40));
        style(b, kind);
        return b;
    }

    /** Changes the colours of a button made here. */
    public static void style(Button b, int kind) {
        Context c = b.getContext();
        boolean light = light(c), main = kind == MAIN;
        int fill = c.getColor(main
                ? (light ? android.R.color.system_primary_light : android.R.color.system_primary_dark)
                : (light ? android.R.color.system_secondary_container_light
                         : android.R.color.system_secondary_container_dark));
        int text = c.getColor(main
                ? (light ? android.R.color.system_on_primary_light : android.R.color.system_on_primary_dark)
                : (light ? android.R.color.system_on_secondary_container_light
                         : android.R.color.system_on_secondary_container_dark));
        int plain = c.getColor(light ? android.R.color.system_on_surface_light : android.R.color.system_on_surface_dark);
        GradientDrawable shape = new GradientDrawable();
        shape.setCornerRadius(dp(c, 20));
        shape.setColor(new ColorStateList(STATES, new int[] {alpha(plain, 31), fill}));
        shape.setStroke(dp(c, 2), new ColorStateList(FOCUS, new int[] {plain, Color.TRANSPARENT}));   // keyboard
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(alpha(text, 61)), shape, null));
        b.setTextColor(new ColorStateList(STATES, new int[] {alpha(plain, 97), text}));
        b.setPadding(dp(c, 20), dp(c, 8), dp(c, 20), dp(c, 8));
    }

    private static boolean light(Context c) {
        TypedArray a = c.obtainStyledAttributes(new int[] {android.R.attr.isLightTheme});
        boolean light = a.getBoolean(0, false);
        a.recycle();
        return light;
    }

    private static int alpha(int color, int alpha) {
        return (color & 0xffffff) | (alpha << 24);
    }

    private static int dp(Context c, int v) {
        return Math.round(v * c.getResources().getDisplayMetrics().density);
    }
}
