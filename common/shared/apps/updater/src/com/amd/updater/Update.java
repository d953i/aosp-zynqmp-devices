/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 *
 * latest.json of the OTA server (ota/ota_publish.py): the newest package for one product and PL design.
 */
package com.amd.updater;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

final class Update {
    private static final int MAX_JSON = 64 * 1024;

    final String product, pl, version, notes, url;
    final long timestamp, payloadOffset, payloadSize;
    final String[] properties;

    private Update(String base, JSONObject j) throws JSONException {
        product = j.getString("product");
        pl = j.getString("pl");
        version = j.getString("version");
        notes = j.optString("notes");
        timestamp = j.getLong("timestamp");
        payloadOffset = j.getLong("payload_offset");
        payloadSize = j.getLong("payload_size");
        JSONArray p = j.getJSONArray("payload_properties");
        properties = new String[p.length()];
        for (int i = 0; i < properties.length; i++) properties[i] = p.getString(i);
        String file = j.getString("file");
        // the package is next to latest.json: never another place, whatever the answer says
        if (!file.matches("[A-Za-z0-9_][A-Za-z0-9._-]*\\.zip")) throw new JSONException("bad file name " + file);
        if (payloadOffset <= 0 || payloadSize <= 0) throw new JSONException("bad payload position");
        url = base + file;
    }

    /** The server's newest package for this product and PL design, or null if it has none. */
    static Update fetch(String server, String product, String pl) throws IOException, JSONException {
        String base = server.replaceAll("/+$", "") + "/" + product + "/" + pl + "/";
        HttpURLConnection c = (HttpURLConnection) new URL(base + "latest.json").openConnection();
        try {
            c.setConnectTimeout(8000);
            c.setReadTimeout(8000);
            c.setUseCaches(false);
            c.setInstanceFollowRedirects(false);
            int code = c.getResponseCode();
            if (code == HttpURLConnection.HTTP_NOT_FOUND) return null;
            if (code != HttpURLConnection.HTTP_OK) throw new IOException("server answered " + code);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            try (InputStream in = c.getInputStream()) {
                byte[] buf = new byte[4096];
                for (int n; (n = in.read(buf)) > 0; ) {
                    out.write(buf, 0, n);
                    if (out.size() > MAX_JSON) throw new IOException("answer too long");
                }
            }
            Update u = new Update(base, new JSONObject(out.toString(StandardCharsets.UTF_8)));
            if (!u.product.equals(product) || !u.pl.equals(pl)) {
                throw new IOException("the server offers " + u.product + "/" + u.pl);
            }
            return u;
        } finally {
            c.disconnect();
        }
    }
}