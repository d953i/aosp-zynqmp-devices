/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * d9ISP: user space interface of the unified d9ISP V4L2 driver (drivers/media/platform/xilinx/d9isp)
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * One d9isp_top pipeline (CSI-2 receiver, defect pixel correction, lens shading, Bayer noise reduction, auto white
 * balance, auto exposure, demosaic, colour matrix, gamma LUT, sharpening, scaler, frame buffer writer) is one media
 * device: sensor -> "d9isp" subdev -> "d9isp" video capture node.
 *
 * Scalar settings are V4L2 controls on the subdev node and on the video node (same handler): v4l2-ctl -l lists
 * them. Tables, statistics, the bypass set and raw register access are the private ioctls below; both nodes take
 * them. Every block's processing can be switched off with its bypass control (pixels pass bit-exact, same latency)
 * or all at once with D9ISP_IOC_S_BYPASS. Register maps: Xilinx-Kria-CAM docs/ISP_*.md.
 */

#ifndef __UAPI_D9ISP_H__
#define __UAPI_D9ISP_H__

#include <linux/ioctl.h>
#include <linux/types.h>
#include <linux/v4l2-controls.h>
#include <linux/videodev2.h>

/* ---------------------------------------------------------------------------------------------------------------
 * Blocks: bit numbers for the bypass mask (D9ISP_IOC_S_BYPASS / G_BYPASS) and d9isp_info.present
 */
#define D9ISP_BLK_CSI2RX	0
#define D9ISP_BLK_DPC		1	/* defect pixel correction */
#define D9ISP_BLK_LSC		2	/* lens shading correction */
#define D9ISP_BLK_BNR		3	/* Bayer noise reduction */
#define D9ISP_BLK_AWB		4	/* auto white balance (gains) */
#define D9ISP_BLK_AE		5	/* auto exposure (digital gain; sensor requests) */
#define D9ISP_BLK_DEMOSAIC	6	/* no bypass in hardware */
#define D9ISP_BLK_CCM		7	/* colour correction matrix */
#define D9ISP_BLK_GAMMA		8	/* gamma LUT */
#define D9ISP_BLK_SHARP		9	/* sharpening */
#define D9ISP_BLK_SCALER	10	/* scaler filters (bypass = nearest pixel; sizes and colour conversion stay) */
#define D9ISP_BLK_FRMBUF	11	/* frame buffer writer */
#define D9ISP_BLK_AF		12	/* auto focus statistics (2026-12-28) */
#define D9ISP_BLK_COUNT		13

/* the blocks with a bypass switch */
#define D9ISP_BYPASS_BLOCKS	((1u << D9ISP_BLK_DPC) | (1u << D9ISP_BLK_LSC) | (1u << D9ISP_BLK_BNR) | \
				 (1u << D9ISP_BLK_AWB) | (1u << D9ISP_BLK_AE) | (1u << D9ISP_BLK_CCM) | \
				 (1u << D9ISP_BLK_GAMMA) | (1u << D9ISP_BLK_SHARP) | (1u << D9ISP_BLK_SCALER))

/* ---------------------------------------------------------------------------------------------------------------
 * Controls (class V4L2_CTRL_CLASS_USER). Q6.10 / Q5.10: 1024 = 1.0. Besides these the driver has the standard
 * V4L2_CID_AUTO_WHITE_BALANCE, V4L2_CID_RED_BALANCE, V4L2_CID_BLUE_BALANCE (AWB), V4L2_CID_EXPOSURE_AUTO (AE),
 * V4L2_CID_SATURATION (CCM) and V4L2_CID_SHARPNESS (sharpening strength).
 */
#define D9ISP_CID_BASE			(V4L2_CID_USER_BASE + 0x1900)

/* bypass, one per block (1 = pixels pass unchanged; applied at the next frame start) */
#define D9ISP_CID_DPC_BYPASS		(D9ISP_CID_BASE + 0x00)
#define D9ISP_CID_LSC_BYPASS		(D9ISP_CID_BASE + 0x01)
#define D9ISP_CID_BNR_BYPASS		(D9ISP_CID_BASE + 0x02)
#define D9ISP_CID_AWB_BYPASS		(D9ISP_CID_BASE + 0x03)
#define D9ISP_CID_AE_BYPASS		(D9ISP_CID_BASE + 0x04)
#define D9ISP_CID_CCM_BYPASS		(D9ISP_CID_BASE + 0x05)
#define D9ISP_CID_GAMMA_BYPASS		(D9ISP_CID_BASE + 0x06)
#define D9ISP_CID_SHARP_BYPASS		(D9ISP_CID_BASE + 0x07)
#define D9ISP_CID_SCALER_BYPASS		(D9ISP_CID_BASE + 0x08)

/* CFA phase of the raw stream (AWB statistics and gains, demosaic): 0 = from the sink pad's media bus code */
#define D9ISP_CID_BAYER			(D9ISP_CID_BASE + 0x0f)	/* menu: auto, RGGB, GRBG, GBRG, BGGR */

/* defect pixel correction */
#define D9ISP_CID_DPC_HOT		(D9ISP_CID_BASE + 0x10)	/* bool: correct pixels above their neighbours */
#define D9ISP_CID_DPC_COLD		(D9ISP_CID_BASE + 0x11)	/* bool: correct pixels below their neighbours */
#define D9ISP_CID_DPC_PAIR		(D9ISP_CID_BASE + 0x12)	/* bool: second largest / smallest (defect pairs) */
#define D9ISP_CID_DPC_MODE		(D9ISP_CID_BASE + 0x13)	/* menu: median, limit, mark */
#define D9ISP_CID_DPC_HOT_ABS		(D9ISP_CID_BASE + 0x14)	/* 0..1023 raw codes */
#define D9ISP_CID_DPC_HOT_REL		(D9ISP_CID_BASE + 0x15)	/* 0..255, /256 of the neighbour */
#define D9ISP_CID_DPC_COLD_ABS		(D9ISP_CID_BASE + 0x16)
#define D9ISP_CID_DPC_COLD_REL		(D9ISP_CID_BASE + 0x17)
#define D9ISP_CID_DPC_FLUSH		(D9ISP_CID_BASE + 0x18)	/* ISP clocks that end a frame */

/* lens shading (gain table: D9ISP_IOC_S_LSC) */
#define D9ISP_CID_LSC_CELL_X		(D9ISP_CID_BASE + 0x20)	/* log2 of the cell width */
#define D9ISP_CID_LSC_CELL_Y		(D9ISP_CID_BASE + 0x21)	/* log2 of the cell height */
#define D9ISP_CID_LSC_BLACK		(D9ISP_CID_BASE + 0x22)	/* black level, raw codes */

/* Bayer noise reduction: tables from a noise model (or raw tables: D9ISP_IOC_S_BNR) */
#define D9ISP_CID_BNR_STRENGTH		(D9ISP_CID_BASE + 0x28)	/* weight of the nearest neighbours, 0..255 */
#define D9ISP_CID_BNR_WIDTH		(D9ISP_CID_BASE + 0x29)	/* noise sigmas per weight step, x100 */
#define D9ISP_CID_BNR_NOISE_A		(D9ISP_CID_BASE + 0x2a)	/* noise variance A + B * (level - black), x100 */
#define D9ISP_CID_BNR_NOISE_B		(D9ISP_CID_BASE + 0x2b)
#define D9ISP_CID_BNR_BLACK		(D9ISP_CID_BASE + 0x2c)	/* black level of the noise model */
#define D9ISP_CID_BNR_FLUSH		(D9ISP_CID_BASE + 0x2d)

/* auto white balance (plus V4L2_CID_AUTO_WHITE_BALANCE, V4L2_CID_RED_BALANCE, V4L2_CID_BLUE_BALANCE, Q6.10) */
#define D9ISP_CID_AWB_ENABLE		(D9ISP_CID_BASE + 0x30)	/* 0: unity gains */
#define D9ISP_CID_AWB_GREEN		(D9ISP_CID_BASE + 0x31)	/* green gain (global), Q6.10 */
#define D9ISP_CID_AWB_BLACK		(D9ISP_CID_BASE + 0x32)	/* black level subtracted before the gains */
#define D9ISP_CID_AWB_SPEED		(D9ISP_CID_BASE + 0x33)	/* each update closes 1/2^speed of the gap */
#define D9ISP_CID_AWB_GAIN_MIN		(D9ISP_CID_BASE + 0x34)	/* auto R/B gain range, Q6.10 */
#define D9ISP_CID_AWB_GAIN_MAX		(D9ISP_CID_BASE + 0x35)
#define D9ISP_CID_AWB_THR_LOW		(D9ISP_CID_BASE + 0x36)	/* raw range counted in the statistics */
#define D9ISP_CID_AWB_THR_HIGH		(D9ISP_CID_BASE + 0x37)
#define D9ISP_CID_AWB_MIN_COUNT		(D9ISP_CID_BASE + 0x38)
#define D9ISP_CID_AWB_ROI_X0		(D9ISP_CID_BASE + 0x39)	/* statistics window x0 <= x < x1, y0 <= y < y1 */
#define D9ISP_CID_AWB_ROI_X1		(D9ISP_CID_BASE + 0x3a)
#define D9ISP_CID_AWB_ROI_Y0		(D9ISP_CID_BASE + 0x3b)
#define D9ISP_CID_AWB_ROI_Y1		(D9ISP_CID_BASE + 0x3c)

/* auto exposure (plus V4L2_CID_EXPOSURE_AUTO: auto / manual) */
#define D9ISP_CID_AE_ENABLE		(D9ISP_CID_BASE + 0x40)	/* 0: unity digital gain */
#define D9ISP_CID_AE_TARGET		(D9ISP_CID_BASE + 0x41)	/* target mean, raw codes */
#define D9ISP_CID_AE_TOLERANCE		(D9ISP_CID_BASE + 0x42)	/* dead band, raw codes */
#define D9ISP_CID_AE_SPEED		(D9ISP_CID_BASE + 0x43)	/* loop gain 1/2^speed */
#define D9ISP_CID_AE_PERIOD		(D9ISP_CID_BASE + 0x44)	/* frames per loop step */
#define D9ISP_CID_AE_SENSOR_DELAY	(D9ISP_CID_BASE + 0x45)	/* frames until a new sensor exposure shows */
#define D9ISP_CID_AE_USE_SENSOR		(D9ISP_CID_BASE + 0x46)	/* integration lines through the sensor */
#define D9ISP_CID_AE_USE_AGAIN		(D9ISP_CID_BASE + 0x47)	/* and its analog gain */
#define D9ISP_CID_AE_LINES		(D9ISP_CID_BASE + 0x48)	/* manual: sensor integration lines */
#define D9ISP_CID_AE_AGAIN		(D9ISP_CID_BASE + 0x49)	/* manual: sensor analog gain, Q6.10 */
#define D9ISP_CID_AE_DGAIN		(D9ISP_CID_BASE + 0x4a)	/* manual: digital gain, Q6.10 */
#define D9ISP_CID_AE_DGAIN_MIN		(D9ISP_CID_BASE + 0x4b)
#define D9ISP_CID_AE_DGAIN_MAX		(D9ISP_CID_BASE + 0x4c)
#define D9ISP_CID_AE_SAT_THR		(D9ISP_CID_BASE + 0x4d)	/* highlight protection: clipped level */
#define D9ISP_CID_AE_SAT_SHIFT		(D9ISP_CID_BASE + 0x4e)	/* back off if more than count >> shift clip */
#define D9ISP_CID_AE_MIN_COUNT		(D9ISP_CID_BASE + 0x4f)
#define D9ISP_CID_AE_REQ_TIMEOUT	(D9ISP_CID_BASE + 0x50)	/* frames a sensor request waits (0: forever) */
#define D9ISP_CID_AE_ROI_X0		(D9ISP_CID_BASE + 0x51)
#define D9ISP_CID_AE_ROI_X1		(D9ISP_CID_BASE + 0x52)
#define D9ISP_CID_AE_ROI_Y0		(D9ISP_CID_BASE + 0x53)
#define D9ISP_CID_AE_ROI_Y1		(D9ISP_CID_BASE + 0x54)

/*
 * colour matrix: out = M x in + offset, rows R, G, B; Q5.10 (-32768..32767). V4L2_CID_SATURATION (x100) is
 * multiplied in (luma weights 0.2126 0.7152 0.0722, grey stays grey). The matrix, offsets and saturation are one
 * cluster: set them in one VIDIOC_S_EXT_CTRLS and they reach the hardware together at one frame start.
 */
#define D9ISP_CID_CCM_ENABLE		(D9ISP_CID_BASE + 0x60)	/* 0: identity */
#define D9ISP_CID_CCM_M00		(D9ISP_CID_BASE + 0x61)	/* M00 M01 M02 M10 .. M22 = 0x61 .. 0x69 */
#define D9ISP_CID_CCM_M(r, c)		(D9ISP_CID_CCM_M00 + 3 * (r) + (c))
#define D9ISP_CID_CCM_OFF_R		(D9ISP_CID_BASE + 0x6a)	/* -2048..2047 output codes */
#define D9ISP_CID_CCM_OFF_G		(D9ISP_CID_BASE + 0x6b)
#define D9ISP_CID_CCM_OFF_B		(D9ISP_CID_BASE + 0x6c)

/*
 * gamma: out = in^(N/10) per channel, N 1..40 (10 = linear). The IDs and names are the AMD v_gamma_lut driver's
 * (V4L2_CID_XILINX_GAMMA_CORR_*), so its scripts keep working. Custom curves: D9ISP_IOC_S_GAMMA_LUT.
 */
#define D9ISP_CID_GAMMA_RED		(V4L2_CID_USER_BASE + 0xc0c1)
#define D9ISP_CID_GAMMA_BLUE		(V4L2_CID_USER_BASE + 0xc0c2)
#define D9ISP_CID_GAMMA_GREEN		(V4L2_CID_USER_BASE + 0xc0c3)

/* sharpening (plus V4L2_CID_SHARPNESS = strength, 64 = 1.0) */
#define D9ISP_CID_SHARP_THRESHOLD	(D9ISP_CID_BASE + 0x70)	/* coring threshold, codes */
#define D9ISP_CID_SHARP_LIMIT		(D9ISP_CID_BASE + 0x71)	/* largest change, codes */
#define D9ISP_CID_SHARP_FLUSH		(D9ISP_CID_BASE + 0x72)

/*
 * auto focus (2026-12-28): V4L2_CID_FOCUS_AUTO (continuous), V4L2_CID_FOCUS_ABSOLUTE (the lens driver's units; with
 * auto focus on it reads the present position), V4L2_CID_AUTO_FOCUS_START / _STOP / _STATUS (a single scan while
 * FOCUS_AUTO is 0). Without the AF block in the bitstream only FOCUS_ABSOLUTE; without a lens both are busy.
 * The window that is measured, in per cent of the frame; a new window starts a scan:
 */
#define D9ISP_CID_AF_WINDOW		(D9ISP_CID_BASE + 0x80)	/* size, 10..100 */
#define D9ISP_CID_AF_CENTER_X		(D9ISP_CID_BASE + 0x81)	/* 0..100 */
#define D9ISP_CID_AF_CENTER_Y		(D9ISP_CID_BASE + 0x82)

/* ---------------------------------------------------------------------------------------------------------------
 * ioctls (subdev and video node)
 */

struct d9isp_info {
	__u32 id;		/* 0x44394953 "D9IS" */
	__u32 version;		/* [31:16] major, [15:0] minor */
	__u32 config;		/* top configuration word (docs/ISP_TOP.md) */
	__u32 max_cols;		/* longest line in pixels */
	__u32 ppc;		/* pixels per clock */
	__u32 obpc;		/* bits per colour after the gamma LUT */
	__u32 lanes;		/* D-PHY data lanes */
	__u32 present;		/* 1 << D9ISP_BLK_* of the blocks in this bitstream */
	__u32 base;		/* physical address of the register window (low 32 bits) */
	char sensor[32];	/* name of the bound sensor subdev ("" if none) */
	__u32 reserved[8];
};

/* one statistics / status snapshot of every block */
struct d9isp_status {
	__u32 streaming;
	__u32 bypass_req;	/* 1 << D9ISP_BLK_*: requested */
	__u32 bypass_active;	/* in effect for the frame in the block now */

	/* CSI-2 receiver: ISR bits seen since the last D9ISP_IOC_CLR_ERRORS (bit 18: line dropped) */
	__u32 csi2_isr_seen;
	__u32 csi2_csr;		/* [31:16] long packets, [1] line buffer full (sticky) */
	__u32 csi2_frames;	/* frame-received interrupts */
	__u32 csi2_errors;	/* error interrupts (ISR & 0x00743fff) */
	__u32 csi2_lines_dropped;
	__u32 csi2_vc0_info;	/* [31:16] lines of the last frame, [15:0] bytes of the last line */
	__u32 csi2_vc0_dt;

	__u32 dpc_hot, dpc_cold, dpc_frames, dpc_size, dpc_late;	/* size: [15:0] width, [31:16] height */
	__u32 lsc_frames, lsc_size;
	__u32 bnr_changed, bnr_frames, bnr_size, bnr_late;

	__u32 awb_gain[3];	/* R G B in effect, Q6.10 */
	__u32 awb_mean[3];	/* Q.8 */
	__u32 awb_count[3];
	__u32 awb_frames, awb_size;

	__u32 ae_mean;		/* Q.4, raw codes */
	__u32 ae_count, ae_sat_count;
	__u32 ae_lines;		/* sensor lines in effect */
	__u32 ae_again;		/* sensor analog gain in effect, Q6.10 */
	__u32 ae_dgain;		/* digital gain in effect, Q6.10 */
	__u32 ae_exposure;	/* lines x again x dgain, Q.10 */
	__u32 ae_converged;
	__u32 ae_frames, ae_size;
	__u32 ae_requests, ae_lapsed;	/* sensor requests posted / not answered in time */
	__u32 ae_answered, ae_syncs, ae_errors;	/* driver: answers, re-syncs, sensor write errors */
	__s32 ae_last_error;
	__u32 ae_lines_min, ae_lines_max, ae_again_min, ae_again_max;	/* limits from the sensor */

	__s32 ccm_matrix[9];	/* in effect, Q5.10 */
	__s32 ccm_offset[3];
	__u32 ccm_frames;

	__u32 sharp_changed, sharp_frames, sharp_size, sharp_late;
	__u32 scaler_dropped;	/* frames dropped at the scaler input */

	__u32 frames;		/* buffers completed by the writer */
	__u32 frames_dropped;	/* frames not returned: no user buffer queued, the next frame overwrote them */

	/* 2026-12-20 (P5; out of reserved[16]: older drivers leave them 0, writers before P5 read 0) */
	__u32 fb_status;	/* writer flags D9ISP_FB_ST_* seen since stream on / D9ISP_IOC_CLR_ERRORS */
	__u32 fb_last;		/* the writer's last frame: [5:0] flags, [31:16] lines written */
	__u32 fb_stall;		/* [15:0] stall limit, [31:16] longest stall (writer clocks) */
	__u32 fb_errors;	/* buffers returned with V4L2_BUF_FLAG_ERROR (cut, short frame, write error) */
	__u32 fb_overflows;	/* of them cut because memory did not take the writes in time */
	__u32 ae_mean_out;	/* Q.4: ae_mean x the frame's digital gain (what AE compares with its target) */

	/* 2026-12-28, auto focus (out of reserved[]) */
	__u32 af_status;	/* V4L2_AUTO_FOCUS_STATUS_* */
	__s32 af_position;	/* lens position, its driver's units */
	__u32 af_scans;
	__u32 af_contrast;	/* of the last frame measured */
	__u32 reserved[6];
};
#define D9ISP_FB_ST_OVERFLOW	(1 << 0)	/* frame cut: the stream waited longer than the stall limit */
#define D9ISP_FB_ST_WRITE_ERROR	(1 << 1)	/* a write answered SLVERR / DECERR */
#define D9ISP_FB_ST_SHORT_FRAME	(1 << 2)	/* the next frame started before HEIGHT lines */
#define D9ISP_FB_ST_LONG_FRAME	(1 << 3)	/* lines after HEIGHT before the next frame (dropped) */
#define D9ISP_FB_ST_SHORT_LINE	(1 << 4)	/* a line shorter than WIDTH */
#define D9ISP_FB_ST_LONG_LINE	(1 << 5)	/* a line longer than WIDTH (cut) */

/* lens shading gain table: 4 grids (pixel position (y & 1) * 2 + (x & 1)) x 32 x 32 nodes, unsigned 4.12 */
struct d9isp_lsc_table {
	__u32 cell_x;		/* log2 of the cell width (5..10 at 2 pixels per clock) */
	__u32 cell_y;		/* log2 of the cell height (3..10) */
	__u32 black;		/* black level, raw codes */
	__u32 reserved;
	__u16 gain[4][32][32];	/* [grid][row][column], 4096 = 1.0 */
};

/* Bayer noise reduction tables */
struct d9isp_bnr_tables {
	__u8 weight[16];	/* weight by difference step */
	__u8 scale[16];		/* steps per difference, per brightness band (code >> 6), 64 = 1 code per step */
	__u32 raw;		/* G: 1 if set by D9ISP_IOC_S_BNR (the model controls then do nothing);
				 * S: D9ISP_BNR_MODEL = back to the model's tables (weight, scale ignored) */
	__u32 reserved[3];
};
#define D9ISP_BNR_MODEL		2

/* gamma LUTs: 10-bit in -> 10-bit out, per channel; S: also sets the gamma controls aside until one is written */
struct d9isp_gamma_lut {
	__u16 lut[3][1024];	/* R, G, B */
};

struct d9isp_bypass {
	__u32 mask;		/* S: which blocks to change */
	__u32 bypass;		/* S: new state of those blocks; G: requested state */
	__u32 active;		/* G: in effect */
	__u32 reserved;
};

/* raw register access in the pipeline's window (offset from the base; absent blocks refused); CAP_SYS_ADMIN */
struct d9isp_reg {
	__u32 offset;
	__u32 value;
};

#define D9ISP_IOC_G_INFO	_IOR('V', BASE_VIDIOC_PRIVATE + 0, struct d9isp_info)
#define D9ISP_IOC_G_STATUS	_IOR('V', BASE_VIDIOC_PRIVATE + 1, struct d9isp_status)
#define D9ISP_IOC_S_LSC		_IOW('V', BASE_VIDIOC_PRIVATE + 2, struct d9isp_lsc_table)
#define D9ISP_IOC_G_LSC		_IOR('V', BASE_VIDIOC_PRIVATE + 3, struct d9isp_lsc_table)
#define D9ISP_IOC_S_BNR		_IOW('V', BASE_VIDIOC_PRIVATE + 4, struct d9isp_bnr_tables)
#define D9ISP_IOC_G_BNR		_IOR('V', BASE_VIDIOC_PRIVATE + 5, struct d9isp_bnr_tables)
#define D9ISP_IOC_S_GAMMA_LUT	_IOW('V', BASE_VIDIOC_PRIVATE + 6, struct d9isp_gamma_lut)
#define D9ISP_IOC_G_GAMMA_LUT	_IOR('V', BASE_VIDIOC_PRIVATE + 7, struct d9isp_gamma_lut)
#define D9ISP_IOC_S_BYPASS	_IOW('V', BASE_VIDIOC_PRIVATE + 8, struct d9isp_bypass)
#define D9ISP_IOC_G_BYPASS	_IOR('V', BASE_VIDIOC_PRIVATE + 9, struct d9isp_bypass)
#define D9ISP_IOC_REG_READ	_IOWR('V', BASE_VIDIOC_PRIVATE + 10, struct d9isp_reg)
#define D9ISP_IOC_REG_WRITE	_IOW('V', BASE_VIDIOC_PRIVATE + 11, struct d9isp_reg)
#define D9ISP_IOC_CLR_ERRORS	_IO('V', BASE_VIDIOC_PRIVATE + 12)

#endif /* __UAPI_D9ISP_H__ */
