// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
package com.amd.updater;

import java.util.Map;

/**
 * What is in the slots a and b. Android has no way for an app to read the build in the slot that is not running, so the
 * app keeps a record: every start writes down the running slot's build, an update the one it puts into the other slot.
 * The record lives in the app's data: a new card starts with an empty one. "boot" is Settings.Global.BOOT_COUNT.
 * No Android classes, tested on the host: ota/SlotsTest.java.
 */
final class Slots {
    static final String STARTED = "started";            // ran in this slot; "seen" = when it started last
    static final String EMPTY = "empty";                // nothing installed since the user data is new
    static final String UNKNOWN = "unknown";            // filled before the app kept this record
    static final String INSTALLING = "installing";
    static final String READY = "ready";                // complete, starts with the next restart
    static final String INCOMPLETE = "incomplete";      // cancelled, failed, or restarted before the end was seen
    static final String NOT_STARTED = "not started";    // U-Boot went back to the other slot

    private final Map<String, String> mRecord;
    final String current;                               // "a", "b", "" without slots

    Slots(Map<String, String> record, String suffix) {
        mRecord = record;
        current = suffix.equals("_a") || suffix.equals("_b") ? suffix.substring(1) : "";
    }

    String other() {
        return current.equals("a") ? "b" : "a";
    }

    /** At every start, and whenever the app opens. "since" = when the system started, milliseconds. */
    void started(String android, String build, long time, int boot, long since) {
        if (current.isEmpty()) return;
        set(current, STARTED, android, build, time, boot);
        // again when the app opens: right after a start the clock of a board without a battery may still be wrong
        mRecord.put(current + ".seen", Long.toString(since));
        String o = other();
        switch (state(o)) {
            case "":            // first start with this app: the first start at all, or an app that came with an update
                set(o, boot <= 1 ? EMPTY : UNKNOWN, "", "", 0, boot);
                break;
            case READY:
                if (boot > boot(o)) mRecord.put(o + ".state", NOT_STARTED);
                break;
            case INSTALLING:
                if (boot > boot(o)) mRecord.put(o + ".state", INCOMPLETE);
                break;
            default:
        }
    }

    /** An update begins to overwrite the other slot. */
    void installing(String android, String build, long time, int boot) {
        if (!current.isEmpty()) set(other(), INSTALLING, android, build, time, boot);
    }

    /** update_engine says that an update waits for the restart; not always one that this app began. */
    void installed(int boot) {
        if (current.isEmpty() || state(other()).equals(READY)) return;
        boolean ours = state(other()).equals(INSTALLING);
        set(other(), READY, ours ? android(other()) : "", ours ? build(other()) : "", ours ? time(other()) : 0, boot);
    }

    /** The update ended without success. */
    void failed() {
        if (!current.isEmpty() && state(other()).equals(INSTALLING)) mRecord.put(other() + ".state", INCOMPLETE);
    }

    String state(String slot) {
        return get(slot, "state");
    }

    /** Android version as shown to the user, "17 QPR2"; "" = not known. */
    String android(String slot) {
        return get(slot, "android");
    }

    String build(String slot) {
        return get(slot, "build");
    }

    /** Build time, seconds; 0 = not known. */
    long time(String slot) {
        return number(slot, "time");
    }

    /** Last start, milliseconds; 0 = not known (also a time before the build was made: the clock was not set). */
    long seen(String slot) {
        long t = number(slot, "seen");
        return t / 1000 < time(slot) ? 0 : t;
    }

    private int boot(String slot) {
        return (int) number(slot, "boot");
    }

    private void set(String slot, String state, String android, String build, long time, int boot) {
        mRecord.put(slot + ".state", state);
        mRecord.put(slot + ".android", android);
        mRecord.put(slot + ".build", build);
        mRecord.put(slot + ".time", Long.toString(time));
        mRecord.put(slot + ".boot", Integer.toString(boot));
        if (!state.equals(STARTED)) mRecord.remove(slot + ".seen");
    }

    private String get(String slot, String key) {
        String v = mRecord.get(slot + "." + key);
        return v == null ? "" : v;
    }

    private long number(String slot, String key) {
        try {
            return Long.parseLong(get(slot, key));
        } catch (NumberFormatException e) {
            return 0;
        }
    }
}
