// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
// Test of the OTAUpdate app's record of the slots on the host: ota/test_package_url.sh
package com.amd.updater;

import java.util.HashMap;
import java.util.Map;

public class SlotsTest {
    static int fails;

    static void check(String what, Slots s, String slot, String state, String build) {
        if (!s.state(slot).equals(state) || !s.build(slot).equals(build)
                || !s.android(slot).equals(build.isEmpty() ? "" : "17 QPR" + build)) {
            fails++;
            System.out.println("FAIL " + what + ": slot " + slot + " " + s.state(slot) + " " + s.build(slot));
        }
    }

    /** A start of the system from the slot. */
    static Slots start(Map<String, String> m, String slot, String build, int boot) {
        Slots s = new Slots(m, "_" + slot);
        s.started("17 QPR" + build, build, 100 + boot, boot, 100000L * boot);
        return s;
    }

    static void seen(String what, Slots s, String slot, long want) {
        if (s.seen(slot) != want) {
            fails++;
            System.out.println("FAIL " + what + ": slot " + slot + " started " + s.seen(slot));
        }
    }

    public static void main(String[] a) {
        // new card, an update, its start, an update back into a
        Map<String, String> m = new HashMap<>();
        Slots s = start(m, "a", "1", 1);
        check("new card", s, "a", Slots.STARTED, "1");
        check("new card", s, "b", Slots.EMPTY, "");
        s = start(m, "a", "1", 2);
        check("second start", s, "b", Slots.EMPTY, "");
        s.installing("17 QPR2", "2", 200, 2);
        check("during", s, "b", Slots.INSTALLING, "2");
        s.started("17 QPR1", "1", 102, 2, 200000);         // the app is opened again
        check("reopened", s, "b", Slots.INSTALLING, "2");
        s.installed(2);
        s.installed(2);
        check("complete", s, "b", Slots.READY, "2");
        seen("update", s, "b", 0);
        s.started("17 QPR1", "1", 102, 2, 200000);
        check("complete, reopened", s, "b", Slots.READY, "2");
        s = start(m, "b", "2", 3);
        check("updated", s, "b", Slots.STARTED, "2");
        check("updated", s, "a", Slots.STARTED, "1");
        seen("last start", s, "a", 200000);
        seen("last start", s, "b", 300000);
        s.started("17 QPR2", "2", 103, 3, 5);
        seen("clock not set", s, "b", 0);
        s.started("17 QPR2", "2", 103, 3, 300100);
        seen("clock set later", s, "b", 300100);
        s.installing("17 QPR3", "3", 300, 3);
        check("overwrites a", s, "a", Slots.INSTALLING, "3");
        s.failed();
        check("cancelled", s, "a", Slots.INCOMPLETE, "3");
        s.failed();
        check("cancelled twice", s, "a", Slots.INCOMPLETE, "3");
        s = start(m, "b", "2", 4);
        check("restart after cancel", s, "a", Slots.INCOMPLETE, "3");
        // does not start: U-Boot returns to b
        s.installing("17 QPR3", "3", 300, 4);
        s.installed(4);
        s = start(m, "b", "2", 5);
        check("went back", s, "a", Slots.NOT_STARTED, "3");
        check("went back", s, "b", Slots.STARTED, "2");
        s = start(m, "b", "2", 6);
        check("still", s, "a", Slots.NOT_STARTED, "3");
        // power off during an update; the app closed until its end, then the restart
        s.installing("17 QPR4", "4", 400, 6);
        s = start(m, "b", "2", 7);
        check("power off", s, "a", Slots.INCOMPLETE, "4");
        s.installing("17 QPR5", "5", 500, 7);
        s = start(m, "a", "5", 8);
        check("end not seen", s, "a", Slots.STARTED, "5");
        // an update from the command line
        s.installed(8);
        check("not by the app", s, "b", Slots.READY, "");
        s = start(m, "b", "6", 9);
        check("not by the app", s, "b", Slots.STARTED, "6");
        // the app came with an update
        m = new HashMap<>();
        s = start(m, "b", "9", 7);
        check("app is new", s, "a", Slots.UNKNOWN, "");
        check("app is new", s, "b", Slots.STARTED, "9");
        // a device without slots
        m = new HashMap<>();
        s = new Slots(m, "");
        s.started("17 QPR1", "1", 1, 1, 1);
        s.installing("17 QPR2", "2", 2, 1);
        s.installed(1);
        s.failed();
        if (!m.isEmpty()) { fails++; System.out.println("FAIL no slots: " + m); }
        System.out.println(fails == 0 ? "Slots: all passed" : fails + " FAILED");
        System.exit(fails == 0 ? 0 : 1);
    }
}
