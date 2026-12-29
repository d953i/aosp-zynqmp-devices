/* SPDX-License-Identifier: GPL-2.0 */
/*
 * d9ISP unified V4L2 driver: internal definitions
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 */

#ifndef __D9ISP_H__
#define __D9ISP_H__

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/list.h>
#include <linux/math64.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <media/media-device.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-subdev.h>
#include <media/videobuf2-v4l2.h>
#include <uapi/linux/d9isp.h>

#include "d9isp-af-algo.h"

#define D9ISP_NAME		"d9isp"

/* ---- register windows inside the 1 MB d9isp_top window (docs/ISP_TOP.md) ---- */
#define D9ISP_CSI2		0x00000
#define D9ISP_INFO		0x02000
#define D9ISP_DPC		0x10000
#define D9ISP_LSC		0x20000
#define D9ISP_BNR		0x30000
#define D9ISP_AWB		0x40000
#define D9ISP_AE		0x50000
#define D9ISP_DMSC		0x60000
#define D9ISP_CCM		0x70000
#define D9ISP_GAMMA		0x80000
#define D9ISP_SHARP		0x90000
#define D9ISP_FB		0xa0000
#define D9ISP_AF		0xb0000
#define D9ISP_SCL		0xc0000		/* H 0xc0000, GPIO 0xd0000, V 0xe0000 */
#define D9ISP_WINDOW		0x100000

/* common to DPC, LSC, BNR, AWB, AE, CCM, sharpening (and gamma / scaler V at their own places) */
#define D9ISP_BYPASS_REG	0x78		/* [0] request, [8] in effect */
#define  D9ISP_BYPASS_ACTIVE	BIT(8)
#define D9ISP_ID_REG		0x7c

/* info block */
#define INFO_ID			0x00
#define  INFO_ID_D9IS		0x44394953
#define INFO_VERSION		0x04
#define INFO_CONFIG		0x08
#define  CFG_PPC		GENMASK(3, 0)
#define  CFG_OBPC		GENMASK(11, 8)
#define  CFG_LANES		GENMASK(14, 12)
#define  CFG_CSI2RX		BIT(16)
#define  CFG_DPC		BIT(17)
#define  CFG_LSC		BIT(18)
#define  CFG_BNR		BIT(19)
#define  CFG_SHARP		BIT(20)
#define  CFG_FRMBUF		BIT(21)
#define  CFG_RGBX10		BIT(22)
#define  CFG_SUB_OUT		BIT(23)	/* scaler YUV 4:2:2 / 4:2:0 out (HAS_SUB_OUT, 2026-12-19) */
#define  CFG_CSC_LIM		BIT(27)	/* scaler CSC_MATRIX 3 / 4 = limited range (2026-12-20) */
#define  CFG_AF			BIT(28)	/* auto focus statistics (2026-12-28) */
#define INFO_MAX_COLS		0x0c
#define INFO_REG_TIMEOUT	0x10	/* register port ports that timed out (R22; 0 before) */

/* CSI-2 receiver (AMD MIPI CSI-2 RX subsystem register map) */
#define CSI_CCR			0x00
#define  CSI_CCR_ENABLE		BIT(0)
#define  CSI_CCR_SOFTRESET	BIT(1)
#define CSI_PCR			0x04
#define CSI_CSR			0x10
#define  CSI_CSR_RIPCD		BIT(0)
#define  CSI_CSR_SPFIFONE	BIT(2)
#define CSI_GIER		0x20
#define CSI_ISR			0x24
#define CSI_IER			0x28
#define CSI_SPKTR		0x30
#define CSI_CLKINFR		0x3c
#define CSI_DLINFR(n)		(0x40 + 4 * (n))
#define CSI_VCINF1(v)		(0x60 + 8 * (v))
#define CSI_VCINF2(v)		(0x64 + 8 * (v))
#define  CSI_INT_FR		BIT(31)
#define  CSI_INT_SPFIFONE	BIT(19)
#define  CSI_INT_SLBF		BIT(18)
#define  CSI_INT_STOP		BIT(17)
#define  CSI_INT_ALL		0xd07e3fff
#define  CSI_INT_ERRORS		0x00743fff
#define  CSI_IER_MASK		(CSI_INT_ALL & ~(BIT(17) | BIT(30)))

/* DPC */
#define DPC_CTRL		0x00
#define DPC_STATUS		0x04
#define DPC_HOT_THR		0x08
#define DPC_COLD_THR		0x0c
#define DPC_FLUSH		0x10
#define DPC_HOT_CNT		0x40
#define DPC_COLD_CNT		0x44
#define DPC_FRAMES		0x48
#define DPC_SIZE		0x4c
#define  ID_DPC			0x44504331	/* "DPC1" */

/* LSC */
#define LSC_CELL		0x00
#define LSC_STATUS		0x04
#define  LSC_ST_GRID		BIT(1)	/* a pixel past node 31 (R6) */
#define  LSC_ST_PENDING		BIT(2)	/* a loaded table waits for the next frame start (P10, 2026-12-20) */
#define  LSC_ST_SHADOW		BIT(3)	/* the core has the shadow table: loads never tear a frame (P10) */
#define LSC_BLACK		0x08
#define LSC_SIZE		0x0c
#define LSC_FRAMES		0x10
#define LSC_GAIN(p, i, j)	(0x4000 + (p) * 0x1000 + ((i) * 32 + (j)) * 4)
#define  ID_LSC			0x4c534331	/* "LSC1" */

/* BNR */
#define BNR_STATUS		0x04
#define BNR_FLUSH		0x10
#define BNR_WEIGHT(j)		(0x20 + 4 * (j))
#define BNR_SCALE(j)		(0x30 + 4 * (j))
#define BNR_CHANGED		0x40
#define BNR_FRAMES		0x48
#define BNR_SIZE		0x4c
#define  ID_BNR			0x424e5231	/* "BNR1" */

/* AWB */
#define AWB_CTRL		0x00
#define  AWB_CTRL_ENABLE	BIT(0)
#define  AWB_CTRL_AUTO		BIT(1)
#define  AWB_CTRL_BAYER		GENMASK(3, 2)
#define AWB_STATUS		0x04
#define AWB_BLACK		0x08
#define AWB_THRESH		0x0c
#define AWB_SPEED		0x10
#define AWB_GAIN_LIMIT		0x14
#define AWB_GAIN_R		0x18
#define AWB_GAIN_G		0x1c
#define AWB_GAIN_B		0x20
#define AWB_CUR_GAIN(c)		(0x24 + 4 * (c))
#define AWB_ROI_X		0x30
#define AWB_ROI_Y		0x34
#define AWB_MIN_COUNT		0x38
#define AWB_MEAN(c)		(0x40 + 4 * (c))
#define AWB_COUNT(c)		(0x4c + 4 * (c))
#define AWB_FRAMES		0x58
#define AWB_SIZE		0x5c
#define  ID_AWB			0x41574231	/* "AWB1" */

/* AE */
#define AE_CTRL			0x00
#define  AE_CTRL_ENABLE		BIT(0)
#define  AE_CTRL_AUTO		BIT(1)
#define  AE_CTRL_SENSOR		BIT(2)
#define  AE_CTRL_REQ_IRQ	BIT(3)
#define  AE_CTRL_IRQ		BIT(4)
#define  AE_CTRL_AGAIN		BIT(6)
#define AE_STATUS		0x04
#define  AE_ST_FRAME		BIT(0)
#define  AE_ST_CONVERGED	BIT(4)
#define AE_TARGET		0x08
#define AE_LOOP			0x0c
#define AE_DGAIN_LIMIT		0x10
#define AE_LLIM			0x14	/* [15:0] min lines, [31:16] max lines */
#define AE_DGAIN		0x18
#define AE_LINES		0x1c
#define AE_SAT			0x20
#define AE_ROI_X		0x24
#define AE_ROI_Y		0x28
#define AE_REQ			0x2c	/* [15:0] lines, [16] analog gain requested, [31] pending */
#define  AE_REQ_LINES		GENMASK(15, 0)
#define  AE_REQ_GAIN		BIT(16)
#define  AE_REQ_PENDING		BIT(31)
#define AE_REQ_AGAIN		0x30	/* [15:0] analog gain, Q6.10 */
#define AE_APPLY		0x34	/* [15:0] lines, [31:16] analog gain, Q6.10 */
#define AE_MIN_COUNT		0x38
#define AE_AGLIM		0x3c	/* [15:0] min analog gain, [31:16] max, Q6.10 */
#define AE_MEAN			0x40
#define AE_COUNT		0x44
#define AE_SAT_COUNT		0x48
#define AE_CUR_DGAIN		0x4c
#define AE_CUR_LINES		0x50
#define AE_EXPOSURE		0x54
#define AE_FRAMES		0x58
#define AE_REQ_STAT		0x5c	/* [15:0] requests, [23:16] lapsed */
#define AE_SIZE			0x60
#define AE_REQ_TMO		0x64
#define AE_AGAIN		0x68
#define AE_CUR_AGAIN		0x6c
#define AE_SYNC			0x70	/* [15:0] lines, [31:16] analog gain, Q6.10: values in effect, no answer */
#define AE_MEAN_OUT		0x74	/* Q.4: AE_MEAN x the frame's digital gain (review R1; 0 before 2026-12-18) */
#define  ID_AE			0x41455f32	/* "AE_2" */
#define AE_GAIN_ONE		1024	/* Q6.10 */
#define AE_GAIN_MAX		0xffff

/* AF */
#define AF_CTRL			0x00
#define  AF_CTRL_ENABLE		BIT(0)
#define  AF_CTRL_SAT		BIT(1)
#define  AF_CTRL_BAYER		GENMASK(3, 2)
#define AF_STATUS		0x04
#define AF_WIN			0x08	/* [15:0] x0, [31:16] y0 */
#define AF_ZONE			0x0c	/* [15:0] width, [31:16] height, pixels */
#define AF_GRID_N		0x10	/* [3:0] zones per row, [7:4] rows */
#define AF_CORE			0x14
#define AF_SAT_TH		0x18
#define AF_FRAMES		0x48
#define AF_SUM_FINE(z)		(0x100 + 4 * (z))	/* z = 8 * row + column */
#define AF_SUM_COARSE(z)	(0x200 + 4 * (z))
#define AF_SUM_LUMA(z)		(0x300 + 4 * (z))
#define  ID_AF			0x41465f31	/* "AF_1" */

/* demosaic, gamma, scaler, writer: HLS-style control */
#define HLS_CTRL		0x00
#define  HLS_START		BIT(0)
#define  HLS_DONE		BIT(1)
#define  HLS_IDLE		BIT(2)
#define  HLS_READY		BIT(3)
#define  HLS_AUTO		BIT(7)
#define HLS_GIE			0x04
#define HLS_IER			0x08
#define HLS_ISR			0x0c

#define DMSC_WIDTH		0x10
#define DMSC_HEIGHT		0x18
#define DMSC_BAYER		0x28

/* CCM */
#define CCM_CTRL		0x00
#define CCM_STATUS		0x04
#define CCM_COMMIT		0x08
#define CCM_M(i)		(0x10 + 4 * (i))
#define CCM_OFF(i)		(0x34 + 4 * (i))
#define CCM_CUR_M(i)		(0x40 + 4 * (i))
#define CCM_CUR_OFF(i)		(0x64 + 4 * (i))
#define CCM_FRAMES		0x70
#define  ID_CCM			0x43434d31	/* "CCM1" */

#define GAMMA_WIDTH		0x10
#define GAMMA_HEIGHT		0x18
#define GAMMA_FORMAT		0x20
#define GAMMA_LUT(c)		(0x800 * ((c) + 1))	/* R 0x800, G 0x1000, B 0x1800 */
#define GAMMA_ENTRIES		1024

/* sharpening */
#define SHARP_STATUS		0x04
#define SHARP_FLUSH		0x10
#define SHARP_STRENGTH		0x20
#define SHARP_THRESH		0x24
#define SHARP_LIMIT		0x28
#define SHARP_CHANGED		0x40
#define SHARP_FRAMES		0x48
#define SHARP_SIZE		0x4c
#define  ID_SHARP		0x53485031	/* "SHP1" */

/* scaler: H at +0, GPIO at +0x10000, V at +0x20000 (from D9ISP_SCL) */
#define SCL_H			0x00000
#define SCL_GPIO		0x10000
#define  SCL_GPIO_VIDEO		BIT(0)
#define  SCL_GPIO_AXIS		BIT(1)
#define SCL_V			0x20000
#define SCLH_HEIGHT		0x10
#define SCLH_WIDTHIN		0x18
#define SCLH_WIDTHOUT		0x20
#define SCLH_COLORMODE		0x28
#define SCLH_PIXELRATE		0x30
#define SCLH_COLORMODEOUT	0x38
#define SCLH_CSC_MATRIX		0x40	/* own (2026-12-19): RGB -> YUV set, older bitstreams ignore it */
#define  SCL_MATRIX_VPSS	0	/* AMD VPSS analog U / V scale, the reset value */
#define  SCL_MATRIX_BT601	1	/* full range (JFIF) */
#define  SCL_MATRIX_BT709	2	/* full range */
#define  SCL_MATRIX_BT601_LIM	3	/* limited range (CFG_CSC_LIM, 2026-12-20) */
#define  SCL_MATRIX_BT709_LIM	4	/* limited range (CFG_CSC_LIM) */
#define SCLV_HEIGHTIN		0x10
#define SCLV_WIDTH		0x18
#define SCLV_HEIGHTOUT		0x20
#define SCLV_LINERATE		0x28
#define SCLV_COLORMODE		0x30
#define SCLV_DROPPED		0x40
#define SCL_COEFF		0x800
#define  SCL_MODE_RGB		0
#define  SCL_MODE_YUV444	1
#define  SCL_MODE_YUV422	2	/* COLORMODEOUT only, CFG_SUB_OUT */
#define  SCL_MODE_YUV420	3

/* frame buffer writer */
#define FB_CTRL			0x00
#define  FB_FLUSH		BIT(5)
#define  FB_FLUSH_DONE		BIT(6)
#define FB_GIE			0x04
#define FB_IER			0x08
#define FB_ISR			0x0c
#define  FB_INT_DONE		BIT(0)
#define  FB_INT_READY		BIT(1)
#define FB_WIDTH		0x10
#define FB_HEIGHT		0x18
#define FB_STRIDE		0x20
#define FB_FORMAT		0x28
#define FB_ADDR_LO		0x30
#define FB_ADDR_HI		0x34
#define FB_ADDR2_LO		0x3c
#define FB_ADDR2_HI		0x40
/* own (P5, 2026-12-20; earlier writers read 0): flags D9ISP_FB_ST_* (uapi) */
#define FB_STATUS		0x70	/* sticky, write 1 to clear; write BIT(31): clear the longest stall */
#define FB_LAST			0x74	/* the last finished frame: [5:0] flags, [31:16] lines */
#define FB_COUNT		0x78	/* [15:0] frames cut by overflow, [31:16] short frames; a write clears */
#define FB_STALL		0x7c	/* [15:0] STALL_MAX clocks (0: never cut), [31:16] longest stall */
/* a frame with these flags is returned as VB2_BUF_STATE_ERROR (short / long lines only count) */
#define FB_LAST_BAD		(D9ISP_FB_ST_OVERFLOW | D9ISP_FB_ST_WRITE_ERROR | D9ISP_FB_ST_SHORT_FRAME)

/* ---- state ---- */

struct d9isp_ae_sensor {
	const char *compatible;
	const char *name;
	u16 hold_reg;
	u32 (*gain_of)(s64 code);
	s64 (*code_of)(u32 gain);
};

/* sensor side of the auto exposure (from d9isp-ae.c) */
struct d9isp_ae {
	const struct d9isp_ae_sensor *sens;
	struct i2c_client *client;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *again;	/* NULL: lines only */
	u32 llim, aglim;		/* last limits written */
	u32 lines, code;		/* what the block was last told (APPLY or SYNC) */
	u32 answers, syncs, errors;
	int last_err;
};

/* auto focus (d9isp-af.c) */
struct d9isp_af {
	struct v4l2_subdev *lens;
	struct v4l2_ctrl *lens_focus;		/* the lens driver's FOCUS_ABSOLUTE */
	struct v4l2_ctrl *focus_auto, *focus;	/* cluster (in this order); focus_auto NULL: no AF block */
	struct v4l2_ctrl *lock;			/* V4L2_CID_3A_LOCK, V4L2_LOCK_FOCUS */
	struct v4l2_ctrl *win[3];		/* cluster: size, centre x, centre y */
	struct d9isp_af_algo algo;
	bool powered;
	bool request, once;			/* a scan is wanted, */
	bool keep;				/* unless the picture is still in focus */
	u32 win_reg, zone_reg;
	u32 skip;				/* frames until the lens has settled */
	u32 since_start, period_us;
	ktime_t t_frame, t_scan;
	u32 frames, mean;			/* last measurement */
	u64 fine, coarse, merit;
	u32 zone[16];
	u32 moves, errors, scan_ms;
	int last_err;
};

struct d9isp_format {
	u32 fourcc;
	u32 fb_id;		/* writer VIDEO_FORMAT */
	u8 bpp;			/* bytes per pixel of plane 0 */
	u8 cmo;			/* scaler COLORMODEOUT: 0 RGB, 1 YUV 4:4:4, 2 YUV 4:2:2, 3 YUV 4:2:0 */
	u8 uv_vdiv;		/* UV plane after the Y plane: 0 none, 1 every line (NV16), 2 every other line (NV12) */
	bool ten_bit;		/* needs a 10-bit stream and the XR30 writer option */
};

struct d9isp_buffer {
	struct vb2_v4l2_buffer vb;
	struct list_head list;
	dma_addr_t addr;
};

struct d9isp {
	struct device *dev;
	void __iomem *base;
	phys_addr_t phys;
	u32 config, version, max_cols;
	u32 ppc, obpc, lanes;
	u32 present;			/* 1 << D9ISP_BLK_* */
	u32 csi_dt;			/* CSI-2 data type (RAW10 0x2b) */

	struct gpio_desc *rst_dmsc, *rst_gamma, *rst_scl, *rst_fb;
	int irq_csi, irq_fb, irq_ae;
	u32 irqs;			/* interrupts requested (freed by hand, before isp) */
	struct clk_bulk_data *clks;
	int nclks;

	struct media_device mdev;
	struct v4l2_device v4l2_dev;
	struct v4l2_async_notifier notifier;
	struct v4l2_subdev sd;
	struct media_pad pads[2];	/* 0 sink (raw from the sensor), 1 source (scaled RGB) */
	struct v4l2_mbus_framefmt fmt[2];
	struct mutex lock;		/* formats, stream state, tables */
	bool streaming;

	/* the sensor */
	struct v4l2_subdev *sensor;
	struct media_pad *sensor_pad;
	struct d9isp_ae ae;
	struct d9isp_af af;
	bool ae_active;			/* sensor requests on (sensor bound with an exposure control) */

	/* controls */
	struct v4l2_ctrl_handler ctrls;
	struct v4l2_ctrl *ccm_ctrl[14];	/* cluster: saturation, enable, M00..M22, offsets R G B (see ctrls.c) */
	struct v4l2_ctrl *bnr_ctrl[5];	/* cluster: strength, width, noise A, noise B, black */
	struct v4l2_ctrl *gamma_ctrl[3];	/* R G B */
	struct v4l2_ctrl *bayer;
	struct v4l2_ctrl *ae_auto, *awb_auto;
	struct v4l2_ctrl *ae_min_count, *awb_min_count;
	spinlock_t reg_lock;		/* read-modify-write of registers shared with the IRQ threads */
	u32 ae_drv_bits;		/* AE CTRL bits the driver owns (SENSOR, REQ_IRQ, IRQ, AGAIN) */
	bool ae_use_sensor, ae_use_again;	/* user's choice, applied when a sensor is bound */

	/* tables (write-only in hardware: the driver keeps the copies) */
	u16 gamma_lut[3][GAMMA_ENTRIES];
	bool gamma_custom;
	struct d9isp_lsc_table *lsc;
	bool lsc_loaded;
	u8 bnr_weight[16], bnr_scale[16];
	bool bnr_raw;

	/* CSI-2 receiver */
	u32 csi_isr_seen, csi_frames, csi_errors, csi_dropped;

	/* capture */
	struct video_device vdev;
	struct media_pad vpad;
	struct vb2_queue queue;
	struct mutex vlock;		/* video node / queue */
	struct v4l2_pix_format pix;
	const struct d9isp_format *vfmt;
	struct v4l2_fract timeperframe;	/* aosp,frame-rates: the rate G/S_PARM report */
	u32 aosp_fps;			/* aosp,sensor-rates: the rate S_PARM picked (0: the sensor mode's) */
	spinlock_t qlock;		/* queued, hw_cur, hw_next */
	struct list_head queued;
	struct d9isp_buffer *hw_cur;	/* buffer of the frame being written */
	struct d9isp_buffer *hw_next;	/* buffer of the next frame (= hw_cur: none queued, that frame is dropped) */
	bool cur_busy;			/* a frame is being written (into hw_cur) */
	u32 sequence, frames, dropped;
	u32 fb_bad, fb_overflows;	/* frames returned with an error (FB_LAST_BAD) / of them cut by overflow */
	bool fb_running;
	struct media_pipeline pipe;
};

static inline u32 isp_rd(struct d9isp *isp, u32 off)
{
	return readl(isp->base + off);
}

static inline void isp_wr(struct d9isp *isp, u32 off, u32 val)
{
	writel(val, isp->base + off);
}

static inline bool isp_has(struct d9isp *isp, unsigned int blk)
{
	return isp->present & BIT(blk);
}

/* d9isp-csi2rx.c */
int d9isp_csi2_init(struct d9isp *isp);
int d9isp_csi2_start(struct d9isp *isp);
void d9isp_csi2_stop(struct d9isp *isp);
irqreturn_t d9isp_csi2_irq(int irq, void *data);
void d9isp_csi2_log_status(struct d9isp *isp);

/* d9isp-3a.c */
extern const struct d9isp_ae_sensor d9isp_ae_sensors[];
extern const unsigned int d9isp_ae_num_sensors;
int d9isp_ae_bind(struct d9isp *isp, struct v4l2_subdev *sensor);
void d9isp_ae_unbind(struct d9isp *isp);
void d9isp_ae_apply_bits(struct d9isp *isp);
irqreturn_t d9isp_ae_irq(int irq, void *data);
void d9isp_reg_update(struct d9isp *isp, u32 off, u32 mask, u32 val);

/* d9isp-af.c */
void d9isp_af_ctrls_init(struct d9isp *isp);
void d9isp_af_bind(struct d9isp *isp);
void d9isp_af_unbind(struct d9isp *isp);
void d9isp_af_start(struct d9isp *isp);
void d9isp_af_stop(struct d9isp *isp);
void d9isp_af_frame(struct d9isp *isp);
void d9isp_af_bayer(struct d9isp *isp, u32 bayer);
void d9isp_af_fill_status(struct d9isp *isp, struct d9isp_status *st);
ssize_t d9isp_af_show(struct d9isp *isp, char *buf);

/* d9isp-blocks.c */
void d9isp_gamma_curve(u16 *lut, unsigned int n);
void d9isp_gamma_write(struct d9isp *isp);
int d9isp_lsc_write(struct d9isp *isp, const struct d9isp_lsc_table *t);
void d9isp_bnr_model(struct d9isp *isp);
void d9isp_bnr_write(struct d9isp *isp);
int d9isp_pipe_start(struct d9isp *isp);
void d9isp_pipe_stop(struct d9isp *isp);
void d9isp_scaler_init(struct d9isp *isp);
u32 d9isp_bayer_of_code(u32 code);
void d9isp_bypass_get(struct d9isp *isp, u32 *req, u32 *active);
void d9isp_bypass_set(struct d9isp *isp, u32 mask, u32 bypass);
u32 d9isp_bypass_reg(unsigned int blk);
void d9isp_status(struct d9isp *isp, struct d9isp_status *st);

/* d9isp-ctrls.c */
int d9isp_ctrls_init(struct d9isp *isp);
long d9isp_ioctl(struct d9isp *isp, unsigned int cmd, void *arg);
void d9isp_ccm_park(struct d9isp *isp);

/* d9isp-core.c */
int d9isp_stream(struct d9isp *isp, bool on);

/* d9isp-video.c */
int d9isp_video_init(struct d9isp *isp);
void d9isp_video_cleanup(struct d9isp *isp);
int d9isp_check_format(struct d9isp *isp);
irqreturn_t d9isp_fb_irq(int irq, void *data);

#endif /* __D9ISP_H__ */
