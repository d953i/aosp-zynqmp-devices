/*
 * Adds the demo clips of the image (/product/media/demo_video/*.mp4) to the shared storage (Movies/Demo) through the
 * media store, once per clip: video players list what the media store knows, not files on /product. A clip the user
 * deletes does not come back (until a data wipe).
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package com.amd.democlips;

import android.content.BroadcastReceiver;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Environment;
import android.os.FileUtils;
import android.provider.MediaStore;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

public class BootReceiver extends BroadcastReceiver {
    private static final String TAG = "DemoClips";
    private static final File CLIPS = new File("/product/media/demo_video");

    @Override
    public void onReceive(Context context, Intent intent) {
        if (!Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) return;
        final PendingResult result = goAsync();
        new Thread(() -> {
            try {
                addClips(context);
            } finally {
                result.finish();
            }
        }, TAG).start();
    }

    private static void addClips(Context context) {
        File[] clips = CLIPS.listFiles((dir, name) -> name.endsWith(".mp4"));
        if (clips == null) {
            Log.w(TAG, "cannot list " + CLIPS);
            return;
        }
        SharedPreferences done = context.getSharedPreferences("done", Context.MODE_PRIVATE);
        for (File clip : clips) {
            if (done.getLong(clip.getName(), 0) == clip.length()) continue;
            try {
                addClip(context.getContentResolver(), clip);
                done.edit().putLong(clip.getName(), clip.length()).commit();
                Log.i(TAG, "added " + clip.getName());
            } catch (IOException | RuntimeException e) {
                Log.e(TAG, "cannot add " + clip, e);  // again at the next boot
            }
        }
    }

    private static void addClip(ContentResolver resolver, File clip) throws IOException {
        ContentValues values = new ContentValues();
        values.put(MediaStore.Video.Media.DISPLAY_NAME, clip.getName());
        values.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
        values.put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_MOVIES + "/Demo");
        values.put(MediaStore.Video.Media.IS_PENDING, 1);
        Uri videos = MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY);
        // an older version of the clip (its size changed): replace it, or the new one becomes "name (1).mp4"
        resolver.delete(videos, MediaStore.Video.Media.DISPLAY_NAME + "=? AND "
                + MediaStore.Video.Media.RELATIVE_PATH + "=?",
                new String[] {clip.getName(), Environment.DIRECTORY_MOVIES + "/Demo/"});
        Uri uri = resolver.insert(videos, values);
        if (uri == null) throw new IOException("media store insert failed");
        try {
            try (InputStream in = new FileInputStream(clip); OutputStream out = resolver.openOutputStream(uri)) {
                if (out == null) throw new IOException("cannot open " + uri);
                FileUtils.copy(in, out);
            }
            values.clear();
            values.put(MediaStore.Video.Media.IS_PENDING, 0);
            resolver.update(uri, values, null, null);
        } catch (IOException | RuntimeException e) {
            resolver.delete(uri, null, null);
            throw e;
        }
    }
}
