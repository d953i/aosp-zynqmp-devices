/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * RGBA8888 -> NV12 conversion engine IP in the ZynqMP PL (hdl/rgba2nv12, any board with the VCU):
 * /dev/rgba2nv12.
 * Both buffers are dma-bufs that must be physically contiguous (CMA heap, gralloc scanout / video encoder buffers).
 */
#ifndef _UAPI_MISC_RGBA2NV12_H
#define _UAPI_MISC_RGBA2NV12_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define RGBA2NV12_FLAG_SWAP_RB	(1 << 0)	/* source bytes B,G,R,A instead of R,G,B,A */

struct rgba2nv12_convert {
	__s32 src_fd;		/* RGBA dma-buf */
	__s32 dst_fd;		/* NV12 dma-buf (Y plane) */
	__s32 dst_uv_fd;	/* UV plane dma-buf, -1: the same buffer as dst_fd */
	__u32 flags;		/* RGBA2NV12_FLAG_* */
	__u64 src_offset;	/* byte offsets into the buffers, multiples of 16 */
	__u64 dst_y_offset;
	__u64 dst_uv_offset;
	__u32 width;		/* pixels, multiple of 4, 32..4096 */
	__u32 height;		/* rows, even, 2..4096 */
	__u32 src_stride;	/* bytes, multiple of 16 */
	__u32 dst_stride;	/* bytes, multiple of 16, Y and UV planes */
	__u32 timeout_ms;	/* 0: 100 ms */
	__u32 cycles;		/* out: engine clock cycles (250 MHz) */
};

#define RGBA2NV12_IOC_CONVERT	_IOWR('R', 0x01, struct rgba2nv12_convert)

#endif
