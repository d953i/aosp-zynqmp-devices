// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
package com.amd.updater;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Where a package may come from. Next to latest.json, whatever the answer says; the one exception: a server address in
 * a GitHub repository (https://raw.githubusercontent.com/OWNER/REPO/BRANCH/ota) may name a file of a release of the same
 * repository, as GitHub keeps large files only there. No Android classes, tested on the host: ota/PackageUrlTest.java.
 */
final class PackageUrl {
    private static final String NAME = "[A-Za-z0-9_][A-Za-z0-9._-]*";
    private static final Pattern RAW =
            Pattern.compile("https://raw\\.githubusercontent\\.com/(" + NAME + "/" + NAME + ")/.+");

    private PackageUrl() {}

    /** OWNER/REPO of a server address on GitHub, else null. */
    static String repo(String server) {
        Matcher m = RAW.matcher(server);
        return m.matches() ? m.group(1) : null;
    }

    /** base: the folder of latest.json with its "/"; file, url: from latest.json (url may be empty). null: refused. */
    static String of(String base, String file, String url) {
        if (!file.matches(NAME + "\\.zip")) return null;
        if (url.isEmpty()) return base + file;
        String repo = repo(base);
        if (repo == null) return null;
        String start = "https://github.com/" + repo + "/releases/download/";
        if (!url.startsWith(start) || !url.endsWith("/" + file)) return null;
        String rest = url.substring(start.length());
        return rest.length() > file.length() + 1
                && rest.substring(0, rest.length() - file.length() - 1).matches(NAME) ? url : null;
    }
}
