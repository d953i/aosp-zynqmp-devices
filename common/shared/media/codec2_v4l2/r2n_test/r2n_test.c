/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
// r2n_test: on-board test of the PL RGBA -> NV12 engine IP (/dev/rgba2nv12) without the encoder.
// CMA dma-heap buffers, random + saturating RGBA, every Y/UV byte compared with the C reference (the engine's
// arithmetic: BT.601 limited, 2x2 sums), padding bytes must stay untouched, then a timing loop.
// Usage (root): r2n_test [width height [loops]]    Claude 2026-12-13
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/ioctl.h>
#include <linux/types.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

// kernel/files/include/uapi/misc/rgba2nv12.h
struct rgba2nv12_convert {
    __s32 src_fd, dst_fd, dst_uv_fd;
    __u32 flags;
    __u64 src_offset, dst_y_offset, dst_uv_offset;
    __u32 width, height, src_stride, dst_stride, timeout_ms, cycles;
};
#define RGBA2NV12_IOC_CONVERT _IOWR('R', 0x01, struct rgba2nv12_convert)
struct rgba2nv12_info {
    __u32 id, clock_hz, reserved[6];
};
#define RGBA2NV12_IOC_INFO _IOR('R', 0x02, struct rgba2nv12_info)

// engine clock cycles per ms: from the driver; 250 MHz when it does not know (older kernel, no clock in
// the device tree)
static double cycles_per_ms(int dev) {
    struct rgba2nv12_info info = { 0 };
    if (ioctl(dev, RGBA2NV12_IOC_INFO, &info) < 0 || !info.clock_hz) {
        printf("engine clock unknown: times assume 250 MHz\n");
        return 250e3;
    }
    printf("engine clock %.3f MHz\n", info.clock_hz / 1e6);
    return info.clock_hz / 1e3;
}

static int heap_alloc(size_t len) {
    int h = open("/dev/dma_heap/default_cma_region", O_RDWR | O_CLOEXEC);
    if (h < 0) { perror("dma_heap default_cma_region"); exit(1); }
    struct dma_heap_allocation_data a = { .len = len, .fd_flags = O_RDWR | O_CLOEXEC };
    if (ioctl(h, DMA_HEAP_IOCTL_ALLOC, &a) < 0) { perror("DMA_HEAP_IOCTL_ALLOC"); exit(1); }
    close(h);
    return a.fd;
}

static void sync_buf(int fd, uint64_t flags) {
    struct dma_buf_sync s = { .flags = flags };
    ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
}

static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int argc, char** argv) {
    int w = argc > 2 ? atoi(argv[1]) : 1280, h = argc > 2 ? atoi(argv[2]) : 720;
    int loops = argc > 3 ? atoi(argv[3]) : 100;
    int sstride = ((w * 4 + 63) / 64) * 64 + 64, dstride = ((w + 63) / 64) * 64;
    size_t slen = (size_t)sstride * h, ylen = (size_t)dstride * h, dlen = ylen + (size_t)dstride * h / 2;
    int dev = open("/dev/rgba2nv12", O_RDWR | O_CLOEXEC);
    if (dev < 0) { perror("/dev/rgba2nv12"); return 1; }
    const double cpm = cycles_per_ms(dev);
    int sfd = heap_alloc(slen), dfd = heap_alloc(dlen);
    uint8_t* s = mmap(NULL, slen, PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
    uint8_t* d = mmap(NULL, dlen, PROT_READ | PROT_WRITE, MAP_SHARED, dfd, 0);
    if (s == MAP_FAILED || d == MAP_FAILED) { perror("mmap"); return 1; }

    int errors = 0;
    for (int swap = 0; swap < 2; swap++) {
        sync_buf(sfd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
        srand(1234 + swap);
        for (size_t i = 0; i < slen; i++) s[i] = rand();
        for (int x = 0; x < 8; x++) {               // white row 0, black row 1 (clamping)
            memset(s + x * 4, 0xff, 3);
            memset(s + sstride + x * 4, 0x00, 3);
        }
        sync_buf(sfd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
        sync_buf(dfd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
        memset(d, 0xee, dlen);
        sync_buf(dfd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

        struct rgba2nv12_convert c = { .src_fd = sfd, .dst_fd = dfd, .dst_uv_fd = -1, .flags = swap,
                                       .dst_uv_offset = ylen, .width = w, .height = h,
                                       .src_stride = sstride, .dst_stride = dstride };
        if (ioctl(dev, RGBA2NV12_IOC_CONVERT, &c) < 0) { perror("RGBA2NV12_IOC_CONVERT"); return 1; }

        sync_buf(dfd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
        int bad = 0;
        const int ri = swap ? 2 : 0, bi = swap ? 0 : 2;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < dstride; x++) {
                const uint8_t* p = s + (size_t)y * sstride + x * 4;
                int exp = x < w ? clamp8((66 * p[ri] + 129 * p[1] + 25 * p[bi] + 0x1080) >> 8) : 0xee;
                int got = d[(size_t)y * dstride + x];
                if (got != exp && bad++ < 5) printf("  Y(%d,%d) %02x expected %02x\n", x, y, got, exp);
            }
        for (int y = 0; y < h / 2; y++)
            for (int x = 0; x < dstride; x++) {
                int exp = 0xee;
                if (x < w) {
                    int xx = x & ~1, sum[3];
                    for (int k = 0; k < 3; k++) {
                        int idx = k == 0 ? ri : k == 1 ? 1 : bi;
                        sum[k] = 0;
                        for (int dy = 0; dy < 2; dy++)
                            for (int dx = 0; dx < 2; dx++)
                                sum[k] += s[(size_t)(2 * y + dy) * sstride + (xx + dx) * 4 + idx];
                    }
                    exp = (x & 1) ? clamp8((112 * sum[0] - 94 * sum[1] - 18 * sum[2] + 4 * 0x8080) >> 10)
                                  : clamp8((-38 * sum[0] - 74 * sum[1] + 112 * sum[2] + 4 * 0x8080) >> 10);
                }
                int got = d[ylen + (size_t)y * dstride + x];
                if (got != exp && bad++ < 5) printf("  UV(%d,%d) %02x expected %02x\n", x, y, got, exp);
            }
        sync_buf(dfd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
        printf("%dx%d %s: %s (%d bad bytes), engine %.3f ms\n", w, h, swap ? "BGRA" : "RGBA",
               bad ? "FAIL" : "PASS", bad, c.cycles / cpm);
        errors += bad;
    }

    double t0 = now_ms(), eng = 0;
    for (int i = 0; i < loops; i++) {
        struct rgba2nv12_convert c = { .src_fd = sfd, .dst_fd = dfd, .dst_uv_fd = -1, .dst_uv_offset = ylen,
                                       .width = w, .height = h, .src_stride = sstride, .dst_stride = dstride };
        if (ioctl(dev, RGBA2NV12_IOC_CONVERT, &c) < 0) { perror("RGBA2NV12_IOC_CONVERT"); return 1; }
        eng += c.cycles / cpm;
    }
    double t = now_ms() - t0;
    printf("%d conversions: %.3f ms each (engine %.3f ms), %.0f MB/s RGBA in\n", loops, t / loops, eng / loops,
           (double)w * h * 4 * loops / t / 1e3);
    return errors ? 1 : 0;
}
