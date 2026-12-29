// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
// Test of the OTAUpdate app's PackageUrl on the host: ota/test_package_url.sh
package com.amd.updater;

public class PackageUrlTest {
    static int fails;

    static void check(String want, String base, String file, String url) {
        String got = PackageUrl.of(base, file, url);
        if (want == null ? got != null : !want.equals(got)) {
            fails++;
            System.out.println("FAIL " + base + " " + file + " " + url + ": " + got);
        }
    }

    public static void main(String[] a) {
        String lan = "http://192.168.1.10:8090/kv260/plc/";
        String raw = "https://raw.githubusercontent.com/me/devices/main/ota/kv260/plc/";
        String rel = "https://github.com/me/devices/releases/download/";
        check(lan + "p-1.zip", lan, "p-1.zip", "");
        check(raw + "p-1.zip", raw, "p-1.zip", "");
        check(rel + "kv260-r5/p-1.zip", raw, "p-1.zip", rel + "kv260-r5/p-1.zip");
        for (String f : new String[] {"", "x", "../p.zip", "a/p.zip", ".zip", "p.zip?x", "http://e/p.zip"}) {
            check(null, lan, f, "");
            check(null, raw, f, rel + "t/" + f);
        }
        // a link only for a server on GitHub, and only into the releases of the same repository
        check(null, lan, "p.zip", rel + "t/p.zip");
        check(null, "https://raw.githubusercontent.com.e.com/me/devices/main/", "p.zip", rel + "t/p.zip");
        check(null, "http://raw.githubusercontent.com/me/devices/main/", "p.zip", rel + "t/p.zip");
        for (String u : new String[] {
                "https://github.com/other/devices/releases/download/t/p.zip",
                "https://github.com/me/other/releases/download/t/p.zip",
                "https://github.com/me/devices2/releases/download/t/p.zip",
                "http://github.com/me/devices/releases/download/t/p.zip",
                "https://github.com.e.com/me/devices/releases/download/t/p.zip",
                "https://github.com@e.com/me/devices/releases/download/t/p.zip",
                rel + "p.zip", rel + "/p.zip", rel + "../p.zip", rel + "a/b/p.zip", rel + "a/../p.zip",
                rel + "../../../../other/x/releases/download/t/p.zip", rel + "t/q.zip", rel + "t/p.zip?x",
                rel + "t%2f../p.zip", rel + "t#/p.zip", "file:///data/p.zip"}) {
            check(null, raw, "p.zip", u);
        }
        System.out.println(fails == 0 ? "PackageUrl: all passed" : fails + " FAILED");
        System.exit(fails == 0 ? 0 : 1);
    }
}
