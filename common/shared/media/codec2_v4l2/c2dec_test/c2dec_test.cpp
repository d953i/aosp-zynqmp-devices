/*
 * c2dec_test: decodes the video track of a file through MediaCodec (NDK) into an I420 file, to check a Codec2
 * decoder (e.g. c2.vcu.avc.decoder) against a reference decoder bit for bit. Byte-buffer mode, color-format
 * COLOR_FormatYUV420Planar (I420) requested, so the output layout is fixed; frames are written cropped.
 *
 *   c2dec_test <input.mp4> <output.yuv | -> [codec name]      ("-": no output file, speed only)
 *
 * Prints the codec, the output format, the frame count and the decode speed.
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <android/binder_process.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

static double nowSec() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int32_t getInt(AMediaFormat* f, const char* key, int32_t def) {
    int32_t v;
    return AMediaFormat_getInt32(f, key, &v) ? v : def;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <input.mp4> <output.yuv|-> [codec name]\n", argv[0]);
        return 2;
    }
    const char* inPath = argv[1];
    const char* outPath = argv[2];
    const char* codecName = argc > 3 ? argv[3] : nullptr;

    setvbuf(stdout, nullptr, _IOLBF, 0);
    // The vendor Codec2 service calls back into this process (listener, buffer pool): without binder threads the first
    // call never returns and the codec stops after 4 inputs (2026-12-15). Apps always have them.
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    int fd = open(inPath, O_RDONLY);
    if (fd < 0) {
        perror(inPath);
        return 1;
    }
    struct stat st;
    fstat(fd, &st);
    AMediaExtractor* ex = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size) != AMEDIA_OK) {
        fprintf(stderr, "extractor: cannot read %s\n", inPath);
        return 1;
    }
    int track = -1;
    const char* mime = nullptr;
    AMediaFormat* trackFormat = nullptr;
    for (size_t i = 0; i < AMediaExtractor_getTrackCount(ex); ++i) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, i);
        const char* m = nullptr;
        if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && !strncmp(m, "video/", 6)) {
            track = (int)i;
            mime = m;
            trackFormat = f;
            break;
        }
        AMediaFormat_delete(f);
    }
    if (track < 0) {
        fprintf(stderr, "no video track\n");
        return 1;
    }
    AMediaExtractor_selectTrack(ex, track);

    AMediaCodec* codec = codecName ? AMediaCodec_createCodecByName(codecName) : AMediaCodec_createDecoderByType(mime);
    if (!codec) {
        fprintf(stderr, "cannot create %s\n", codecName ? codecName : mime);
        return 1;
    }
    char* name = nullptr;
    AMediaCodec_getName(codec, &name);
    printf("codec %s, %s, input %s\n", name ? name : "?", mime, AMediaFormat_toString(trackFormat));
    if (name) AMediaCodec_releaseName(codec, name);

    AMediaFormat_setInt32(trackFormat, AMEDIAFORMAT_KEY_COLOR_FORMAT, 19 /* COLOR_FormatYUV420Planar */);
    if (AMediaCodec_configure(codec, trackFormat, nullptr, nullptr, 0) != AMEDIA_OK ||
        AMediaCodec_start(codec) != AMEDIA_OK) {
        fprintf(stderr, "configure/start failed\n");
        return 1;
    }

    FILE* out = strcmp(outPath, "-") ? fopen(outPath, "wb") : nullptr;
    if (strcmp(outPath, "-") && !out) {
        perror(outPath);
        return 1;
    }

    int32_t width = 0, height = 0, stride = 0, sliceHeight = 0, colorFormat = 0;
    int32_t cropL = 0, cropT = 0, cropR = -1, cropB = -1;
    bool inputDone = false, outputDone = false;
    int frames = 0, inputs = 0;
    const double t0 = nowSec();
    double tFirst = 0;
    int idle = 0;

    while (!outputDone) {
        if (!inputDone) {
            ssize_t ib = AMediaCodec_dequeueInputBuffer(codec, 10000);
            if (ib >= 0) {
                size_t cap;
                uint8_t* buf = AMediaCodec_getInputBuffer(codec, ib, &cap);
                ssize_t n = AMediaExtractor_readSampleData(ex, buf, cap);
                if (n < 0) {
                    AMediaCodec_queueInputBuffer(codec, ib, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    inputDone = true;
                } else {
                    AMediaCodec_queueInputBuffer(codec, ib, 0, n, AMediaExtractor_getSampleTime(ex), 0);
                    AMediaExtractor_advance(ex);
                    ++inputs;
                }
            }
        }
        AMediaCodecBufferInfo info;
        ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec, &info, inputDone ? 100000 : 0);
        if (ob >= 0) {
            if (info.size > 0) {
                if (!frames) tFirst = nowSec() - t0;
                size_t cap;
                uint8_t* buf = AMediaCodec_getOutputBuffer(codec, ob, &cap);
                if (out && buf) {
                    const int32_t w = cropR >= 0 ? cropR - cropL + 1 : width;
                    const int32_t h = cropB >= 0 ? cropB - cropT + 1 : height;
                    const int32_t s = stride ? stride : width;
                    const int32_t sh = sliceHeight ? sliceHeight : height;
                    const uint8_t* y = buf + info.offset;
                    // I420: Y (s x sh), then U and V (s/2 x sh/2)
                    const uint8_t* u = y + (size_t)s * sh;
                    const uint8_t* v = u + (size_t)(s / 2) * (sh / 2);
                    for (int32_t r = 0; r < h; ++r) fwrite(y + (size_t)(cropT + r) * s + cropL, 1, w, out);
                    for (int32_t r = 0; r < h / 2; ++r) {
                        fwrite(u + (size_t)(cropT / 2 + r) * (s / 2) + cropL / 2, 1, w / 2, out);
                    }
                    for (int32_t r = 0; r < h / 2; ++r) {
                        fwrite(v + (size_t)(cropT / 2 + r) * (s / 2) + cropL / 2, 1, w / 2, out);
                    }
                }
                ++frames;
            }
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) outputDone = true;
            AMediaCodec_releaseOutputBuffer(codec, ob, false);
        } else if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* f = AMediaCodec_getOutputFormat(codec);
            width = getInt(f, AMEDIAFORMAT_KEY_WIDTH, 0);
            height = getInt(f, AMEDIAFORMAT_KEY_HEIGHT, 0);
            stride = getInt(f, AMEDIAFORMAT_KEY_STRIDE, width);
            sliceHeight = getInt(f, AMEDIAFORMAT_KEY_SLICE_HEIGHT, height);
            colorFormat = getInt(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0);
            int32_t l, t, r, b;
            if (AMediaFormat_getRect(f, AMEDIAFORMAT_KEY_DISPLAY_CROP, &l, &t, &r, &b)) {
                cropL = l;
                cropT = t;
                cropR = r;
                cropB = b;
            }
            printf("output format: %s\n", AMediaFormat_toString(f));
            if (colorFormat != 19) fprintf(stderr, "warning: color-format %d, not I420: output layout assumed I420\n",
                                           colorFormat);
            AMediaFormat_delete(f);
        } else if (ob != AMEDIACODEC_INFO_TRY_AGAIN_LATER && ob != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
            fprintf(stderr, "dequeueOutputBuffer: %zd\n", ob);
            break;
        } else if (inputDone && ob == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            if (++idle > 50) {  // 5 s without output after end of input
                fprintf(stderr, "timeout waiting for output (%d frames)\n", frames);
                break;
            }
        }
    }
    const double t = nowSec() - t0;
    printf("%d inputs, %d frames, %.3f s, %.1f fps (first frame after %.0f ms)%s\n", inputs, frames, t,
           frames / t, tFirst * 1000, outputDone ? "" : ", NO END OF STREAM");

    if (out) fclose(out);
    AMediaCodec_stop(codec);
    AMediaCodec_delete(codec);
    AMediaFormat_delete(trackFormat);
    AMediaExtractor_delete(ex);
    close(fd);
    /*
     * Off 2026-12-19 (FORTIFY "pthread_mutex_lock called on a destroyed mutex" at exit, 1 run in 4 on the KV260):
     * return outputDone ? 0 : 1;
     * exit() runs the static destructors while a binder pool thread may still be in a Codec2 callback; leave
     * without them.
     */
    fflush(stdout);
    fflush(stderr);
    _exit(outputDone ? 0 : 1);
}
