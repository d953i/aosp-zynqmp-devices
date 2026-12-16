/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 *
 * HDMI Input: shows a camera of the external camera HAL full screen (an external one first: the ZCU104 TRD's HDMI
 * RX -> VPSS -> frmbuf_wr pipeline, /dev/video0), keeps retrying while there is no signal, and records the input
 * to Movies/HDMI Input/ (MediaRecorder, H.264 in MP4: the VCU encoder). Camera2 API, no AndroidX.
 */
package com.amd.hdmiinput;

import android.Manifest;
import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Matrix;
import android.graphics.SurfaceTexture;
import android.hardware.camera2.CameraAccessException;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.TotalCaptureResult;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.MediaRecorder;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.MediaStore;
import android.util.Log;
import android.util.Range;
import android.util.Size;
import android.view.Gravity;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.TextView;

import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.List;
import java.util.Locale;

public class MainActivity extends Activity implements TextureView.SurfaceTextureListener {
    private static final String TAG = "HdmiInput";
    private static final int REQ_CAMERA = 1;
    private static final long RETRY_MS = 2000;
    /* the stream size: the VPSS scales the input to it in hardware, the HAL then only copies */
    private static final int WANT_W = 1280, WANT_H = 720, FPS = 30;
    private static final int BITRATE = 8_000_000;

    private final Handler mUi = new Handler(Looper.getMainLooper());
    private HandlerThread mCamThread;
    private Handler mCam;
    private CameraManager mManager;
    private TextureView mView;
    private TextView mStatus;
    private Button mRecButton;

    private String mCameraId;
    private CameraDevice mDevice;
    private CameraCaptureSession mSession;
    private Size mSize;
    private boolean mResumed;

    private MediaRecorder mRecorder;
    private Uri mRecUri;
    private ParcelFileDescriptor mRecFd;
    private long mRecStart;

    private int mFrames;
    private long mFpsT0;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        mManager = getSystemService(CameraManager.class);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        mView = new TextureView(this);
        mView.setSurfaceTextureListener(this);
        root.addView(mView, new FrameLayout.LayoutParams(-1, -1));

        mStatus = new TextView(this);
        mStatus.setTextColor(Color.WHITE);
        mStatus.setShadowLayer(4, 0, 0, Color.BLACK);
        mStatus.setTextSize(16);
        mStatus.setPadding(24, 16, 24, 16);
        root.addView(mStatus, new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.START));

        mRecButton = new Button(this);
        mRecButton.setText("Record");
        mRecButton.setEnabled(false);
        mRecButton.setOnClickListener(v -> toggleRecording());
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.END);
        lp.setMargins(0, 0, 32, 32);
        root.addView(mRecButton, lp);

        // Apps are laid out edge to edge (SDK 35+): keep the video, the status and the Record button clear of the
        // status bar, the taskbar / navigation buttons and cutouts; the black root fills behind them. Ignoring
        // visibility: the status bar reports itself hidden (inset 0) here but still draws the clock and the
        // camera privacy dot over the window.
        root.setOnApplyWindowInsetsListener((v, in) -> {
            Insets i = Insets.max(in.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars()),
                    in.getInsets(WindowInsets.Type.displayCutout()));
            v.setPadding(i.left, i.top, i.right, i.bottom);
            return WindowInsets.CONSUMED;
        });

        setContentView(root);
        status("Starting");
    }

    @Override
    protected void onResume() {
        super.onResume();
        mResumed = true;
        mCamThread = new HandlerThread("hdmi-cam");
        mCamThread.start();
        mCam = new Handler(mCamThread.getLooper());
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] {Manifest.permission.CAMERA}, REQ_CAMERA);
        } else {
            tryOpen();
        }
    }

    @Override
    protected void onPause() {
        mResumed = false;
        mUi.removeCallbacksAndMessages(null);
        stopRecording();
        closeCamera();
        mCamThread.quitSafely();
        super.onPause();
    }

    @Override
    public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        if (req == REQ_CAMERA && res.length > 0 && res[0] == PackageManager.PERMISSION_GRANTED) {
            tryOpen();
        } else {
            status("No camera permission");
        }
    }

    private void status(String s) {
        mUi.post(() -> mStatus.setText(s));
    }

    /* an external camera first (HDMI input), else the first one */
    private String pickCamera() throws CameraAccessException {
        String[] ids = mManager.getCameraIdList();
        for (String id : ids) {
            Integer f = mManager.getCameraCharacteristics(id).get(CameraCharacteristics.LENS_FACING);
            if (f != null && f == CameraCharacteristics.LENS_FACING_EXTERNAL) return id;
        }
        return ids.length > 0 ? ids[0] : null;
    }

    private Size pickSize(StreamConfigurationMap map) {
        Size[] sizes = map.getOutputSizes(SurfaceTexture.class);
        Size best = null;
        for (Size s : sizes) {
            if (s.getWidth() == WANT_W && s.getHeight() == WANT_H) return s;
            if (s.getWidth() <= WANT_W && (best == null || s.getWidth() * s.getHeight() > best.getWidth() * best.getHeight()))
                best = s;
        }
        return best != null ? best : sizes[0];
    }

    private void retryLater(String why) {
        Log.w(TAG, why);
        status(why + " - retrying");
        mUi.removeCallbacksAndMessages(null);
        mUi.postDelayed(this::tryOpen, RETRY_MS);
    }

    private void tryOpen() {
        if (!mResumed || !mView.isAvailable()) return;
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return;
        closeCamera();
        try {
            mCameraId = pickCamera();
            if (mCameraId == null) {
                retryLater("No video input found");
                return;
            }
            CameraCharacteristics cc = mManager.getCameraCharacteristics(mCameraId);
            mSize = pickSize(cc.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP));
            status("Opening camera " + mCameraId + " " + mSize);
            mManager.openCamera(mCameraId, new CameraDevice.StateCallback() {
                @Override
                public void onOpened(CameraDevice d) {
                    mDevice = d;
                    startSession(false);
                }

                @Override
                public void onDisconnected(CameraDevice d) {
                    closeQuietly(d);
                    mDevice = null;
                    retryLater("Video input disconnected");
                }

                @Override
                public void onError(CameraDevice d, int error) {
                    closeQuietly(d);
                    mDevice = null;
                    retryLater("No HDMI signal (camera error " + error + ")");
                }
            }, mCam);
        } catch (CameraAccessException | SecurityException | IllegalArgumentException e) {
            retryLater("Camera: " + e.getMessage());
        }
    }

    private void closeCamera() {
        if (mSession != null) {
            mSession.close();
            mSession = null;
        }
        if (mDevice != null) {
            closeQuietly(mDevice);
            mDevice = null;
        }
    }

    // A device the camera service already dropped (evicted, service restart) throws from close()
    // ("Death link does not exist"): it is gone anyway, and the retry must not take the app down.
    private static void closeQuietly(CameraDevice d) {
        try {
            d.close();
        } catch (RuntimeException e) {
            Log.w(TAG, "close: " + e);
        }
    }

    private void fitPreview() {
        mUi.post(() -> {
            float vw = mView.getWidth(), vh = mView.getHeight();
            if (vw == 0 || vh == 0 || mSize == null) return;
            float ar = (float) mSize.getWidth() / mSize.getHeight();
            float w = vw, h = vw / ar;
            if (h > vh) {
                h = vh;
                w = vh * ar;
            }
            Matrix m = new Matrix();
            m.setScale(w / vw, h / vh, vw / 2, vh / 2);
            mView.setTransform(m);
        });
    }

    private void startSession(boolean record) {
        if (mDevice == null) return;
        try {
            SurfaceTexture st = mView.getSurfaceTexture();
            st.setDefaultBufferSize(mSize.getWidth(), mSize.getHeight());
            Surface preview = new Surface(st);
            List<Surface> outs = new ArrayList<>(Arrays.asList(preview));
            if (record) outs.add(mRecorder.getSurface());
            fitPreview();
            mDevice.createCaptureSession(outs, new CameraCaptureSession.StateCallback() {
                @Override
                public void onConfigured(CameraCaptureSession s) {
                    mSession = s;
                    try {
                        CaptureRequest.Builder b = mDevice.createCaptureRequest(
                                record ? CameraDevice.TEMPLATE_RECORD : CameraDevice.TEMPLATE_PREVIEW);
                        for (Surface o : outs) b.addTarget(o);
                        b.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, new Range<>(FPS, FPS));
                        mFrames = 0;
                        mFpsT0 = SystemClock.elapsedRealtime();
                        s.setRepeatingRequest(b.build(), new CameraCaptureSession.CaptureCallback() {
                            @Override
                            public void onCaptureCompleted(CameraCaptureSession ss, CaptureRequest r,
                                    TotalCaptureResult res) {
                                onFrame();
                            }
                        }, mCam);
                        if (record) {
                            mRecorder.start();
                            mRecStart = SystemClock.elapsedRealtime();
                        }
                        mUi.post(() -> {
                            mRecButton.setEnabled(true);
                            mRecButton.setText(record ? "Stop" : "Record");
                        });
                    } catch (CameraAccessException | IllegalStateException e) {
                        retryLater("Capture: " + e.getMessage());
                    }
                }

                @Override
                public void onConfigureFailed(CameraCaptureSession s) {
                    retryLater("Session configuration failed");
                }
            }, mCam);
        } catch (CameraAccessException | IllegalStateException e) {
            retryLater("Session: " + e.getMessage());
        }
    }

    private void onFrame() {
        mFrames++;
        long now = SystemClock.elapsedRealtime();
        if (now - mFpsT0 >= 1000) {
            float fps = mFrames * 1000f / (now - mFpsT0);
            mFrames = 0;
            mFpsT0 = now;
            String rec = mRecorder != null
                    ? String.format(Locale.US, "  REC %ds", (now - mRecStart) / 1000) : "";
            status(String.format(Locale.US, "HDMI input  %dx%d  %.1f fps%s", mSize.getWidth(), mSize.getHeight(),
                    fps, rec));
        }
    }

    private void toggleRecording() {
        mRecButton.setEnabled(false);
        if (mRecorder != null) {
            mCam.post(() -> {
                stopRecording();
                closeSessionOnly();
                startSession(false);
            });
        } else {
            mCam.post(() -> {
                try {
                    prepareRecorder();
                    closeSessionOnly();
                    startSession(true);
                } catch (Exception e) {
                    Log.e(TAG, "recorder", e);
                    releaseRecorder(false);
                    status("Recording failed: " + e.getMessage());
                    startSession(false);
                }
            });
        }
    }

    private void closeSessionOnly() {
        if (mSession != null) {
            try {
                mSession.stopRepeating();
            } catch (CameraAccessException | IllegalStateException e) {
                // the session goes away anyway
            }
            mSession.close();
            mSession = null;
        }
    }

    private void prepareRecorder() throws Exception {
        String name = "HDMI_" + new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date()) + ".mp4";
        ContentValues cv = new ContentValues();
        cv.put(MediaStore.Video.Media.DISPLAY_NAME, name);
        cv.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
        cv.put(MediaStore.Video.Media.RELATIVE_PATH, Environment.DIRECTORY_MOVIES + "/HDMI Input");
        cv.put(MediaStore.Video.Media.IS_PENDING, 1);
        ContentResolver cr = getContentResolver();
        mRecUri = cr.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, cv);
        mRecFd = cr.openFileDescriptor(mRecUri, "w");

        mRecorder = new MediaRecorder(this);
        mRecorder.setVideoSource(MediaRecorder.VideoSource.SURFACE);
        mRecorder.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4);
        mRecorder.setOutputFile(mRecFd.getFileDescriptor());
        mRecorder.setVideoEncoder(MediaRecorder.VideoEncoder.H264);
        mRecorder.setVideoSize(mSize.getWidth(), mSize.getHeight());
        mRecorder.setVideoFrameRate(FPS);
        mRecorder.setVideoEncodingBitRate(BITRATE);
        mRecorder.prepare();
        Log.i(TAG, "recording to " + name);
    }

    private void stopRecording() {
        if (mRecorder == null) return;
        boolean ok = true;
        try {
            mRecorder.stop();
        } catch (RuntimeException e) {
            ok = false; // no frame was written
        }
        releaseRecorder(ok);
    }

    private void releaseRecorder(boolean keep) {
        if (mRecorder != null) {
            mRecorder.release();
            mRecorder = null;
        }
        try {
            if (mRecFd != null) mRecFd.close();
        } catch (Exception e) {
            // nothing to do
        }
        mRecFd = null;
        if (mRecUri != null) {
            ContentResolver cr = getContentResolver();
            if (keep) {
                ContentValues cv = new ContentValues();
                cv.put(MediaStore.Video.Media.IS_PENDING, 0);
                cr.update(mRecUri, cv, null, null);
                status("Saved to Movies/HDMI Input");
            } else {
                cr.delete(mRecUri, null, null);
            }
            mRecUri = null;
        }
    }

    @Override
    public void onSurfaceTextureAvailable(SurfaceTexture st, int w, int h) {
        tryOpen();
    }

    @Override
    public void onSurfaceTextureSizeChanged(SurfaceTexture st, int w, int h) {
        fitPreview();
    }

    @Override
    public boolean onSurfaceTextureDestroyed(SurfaceTexture st) {
        return true;
    }

    @Override
    public void onSurfaceTextureUpdated(SurfaceTexture st) {
    }
}
