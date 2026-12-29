// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: V4L2 controls and private ioctls
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * Most controls are one register field (table below, ctrl->priv points at the entry). The colour matrix with
 * saturation and the noise reduction model are clusters (one hardware update for the set), gamma and the AE sensor
 * switches have their own code. The handler's lock is the driver's mutex, so control writes are serialised with
 * stream start / stop and the ioctls.
 */

#include <linux/capability.h>
#include <linux/math64.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "d9isp.h"

struct d9isp_cdef {
	u32 id;
	const char *name;		/* NULL: standard control */
	enum v4l2_ctrl_type type;
	s64 min, max, def;
	u8 blk;
	u32 reg;			/* absolute offset in the window; 0: no plain field */
	u8 shift, width;
	const char * const *menu;
};

static const char * const d9isp_bayer_menu[] = { "From format", "RGGB", "GRBG", "GBRG", "BGGR", NULL };
static const char * const d9isp_dpc_mode_menu[] = { "Median", "Limit", "Mark", NULL };

#define B(_id, _name, _blk, _reg, _def) \
	{ _id, _name, V4L2_CTRL_TYPE_BOOLEAN, 0, 1, _def, _blk, _reg, 0, 1 }
#define I(_id, _name, _min, _max, _def, _blk, _reg, _shift, _width) \
	{ _id, _name, V4L2_CTRL_TYPE_INTEGER, _min, _max, _def, _blk, _reg, _shift, _width }
#define S(_id, _min, _max, _def, _blk, _reg, _shift, _width) \
	{ _id, NULL, V4L2_CTRL_TYPE_INTEGER, _min, _max, _def, _blk, _reg, _shift, _width }

static const struct d9isp_cdef d9isp_cdefs[] = {
	/* bypass (defaults: d9isp_bypass_default) */
	B(D9ISP_CID_DPC_BYPASS,    "DPC Bypass",    D9ISP_BLK_DPC,    D9ISP_DPC + D9ISP_BYPASS_REG, 0),
	B(D9ISP_CID_LSC_BYPASS,    "LSC Bypass",    D9ISP_BLK_LSC,    D9ISP_LSC + D9ISP_BYPASS_REG, 1),
	B(D9ISP_CID_BNR_BYPASS,    "BNR Bypass",    D9ISP_BLK_BNR,    D9ISP_BNR + D9ISP_BYPASS_REG, 1),
	B(D9ISP_CID_AWB_BYPASS,    "AWB Bypass",    D9ISP_BLK_AWB,    D9ISP_AWB + D9ISP_BYPASS_REG, 0),
	B(D9ISP_CID_AE_BYPASS,     "AE Bypass",     D9ISP_BLK_AE,     D9ISP_AE + D9ISP_BYPASS_REG, 0),
	B(D9ISP_CID_CCM_BYPASS,    "CCM Bypass",    D9ISP_BLK_CCM,    D9ISP_CCM + D9ISP_BYPASS_REG, 0),
	B(D9ISP_CID_GAMMA_BYPASS,  "Gamma Bypass",  D9ISP_BLK_GAMMA,  D9ISP_GAMMA + D9ISP_BYPASS_REG, 0),
	B(D9ISP_CID_SHARP_BYPASS,  "Sharp Bypass",  D9ISP_BLK_SHARP,  D9ISP_SHARP + D9ISP_BYPASS_REG, 1),
	B(D9ISP_CID_SCALER_BYPASS, "Scaler Bypass", D9ISP_BLK_SCALER, D9ISP_SCL + SCL_V + D9ISP_BYPASS_REG, 0),

	{ D9ISP_CID_BAYER, "Bayer Phase", V4L2_CTRL_TYPE_MENU, 0, 4, 0, D9ISP_BLK_DEMOSAIC, 0, 0, 0,
	  d9isp_bayer_menu },

	/* defect pixel correction */
	B(D9ISP_CID_DPC_HOT,  "DPC Hot Pixels",  D9ISP_BLK_DPC, D9ISP_DPC + DPC_CTRL, 1),
	B(D9ISP_CID_DPC_COLD, "DPC Cold Pixels", D9ISP_BLK_DPC, D9ISP_DPC + DPC_CTRL, 1),
	B(D9ISP_CID_DPC_PAIR, "DPC Pairs",       D9ISP_BLK_DPC, D9ISP_DPC + DPC_CTRL, 0),
	{ D9ISP_CID_DPC_MODE, "DPC Mode", V4L2_CTRL_TYPE_MENU, 0, 2, 0, D9ISP_BLK_DPC, D9ISP_DPC + DPC_CTRL, 4, 2,
	  d9isp_dpc_mode_menu },
	I(D9ISP_CID_DPC_HOT_ABS,  "DPC Hot Threshold",       0, 1023, 32, D9ISP_BLK_DPC, D9ISP_DPC + DPC_HOT_THR, 0, 10),
	I(D9ISP_CID_DPC_HOT_REL,  "DPC Hot Relative /256",   0, 255, 32, D9ISP_BLK_DPC, D9ISP_DPC + DPC_HOT_THR, 16, 8),
	I(D9ISP_CID_DPC_COLD_ABS, "DPC Cold Threshold",      0, 1023, 32, D9ISP_BLK_DPC, D9ISP_DPC + DPC_COLD_THR, 0, 10),
	I(D9ISP_CID_DPC_COLD_REL, "DPC Cold Relative /256",  0, 255, 32, D9ISP_BLK_DPC, D9ISP_DPC + DPC_COLD_THR, 16, 8),
	I(D9ISP_CID_DPC_FLUSH,    "DPC Flush Clocks",        0, 1048575, 16384, D9ISP_BLK_DPC, D9ISP_DPC + DPC_FLUSH, 0, 20),

	/* lens shading */
	I(D9ISP_CID_LSC_CELL_X, "LSC Cell Width log2",  4, 10, 8, D9ISP_BLK_LSC, D9ISP_LSC + LSC_CELL, 0, 4),
	I(D9ISP_CID_LSC_CELL_Y, "LSC Cell Height log2", 3, 10, 8, D9ISP_BLK_LSC, D9ISP_LSC + LSC_CELL, 8, 4),
	I(D9ISP_CID_LSC_BLACK,  "LSC Black Level",      0, 1023, 0, D9ISP_BLK_LSC, D9ISP_LSC + LSC_BLACK, 0, 10),

	/* Bayer noise reduction (model cluster: no plain field) */
	I(D9ISP_CID_BNR_STRENGTH, "BNR Strength",           0, 255, 228, D9ISP_BLK_BNR, 0, 0, 0),
	I(D9ISP_CID_BNR_WIDTH,    "BNR Width x100",         10, 400, 50, D9ISP_BLK_BNR, 0, 0, 0),
	I(D9ISP_CID_BNR_NOISE_A,  "BNR Noise A x100",       0, 1000000, 400, D9ISP_BLK_BNR, 0, 0, 0),
	I(D9ISP_CID_BNR_NOISE_B,  "BNR Noise B x100",       0, 1000000, 25, D9ISP_BLK_BNR, 0, 0, 0),
	I(D9ISP_CID_BNR_BLACK,    "BNR Black Level",        0, 1023, 0, D9ISP_BLK_BNR, 0, 0, 0),
	I(D9ISP_CID_BNR_FLUSH,    "BNR Flush Clocks",       0, 1048575, 32768, D9ISP_BLK_BNR, D9ISP_BNR + BNR_FLUSH, 0, 20),

	/* auto white balance */
	{ V4L2_CID_AUTO_WHITE_BALANCE, NULL, V4L2_CTRL_TYPE_BOOLEAN, 0, 1, 1, D9ISP_BLK_AWB, D9ISP_AWB + AWB_CTRL, 1, 1 },
	S(V4L2_CID_RED_BALANCE,  1, 0xffff, 1024, D9ISP_BLK_AWB, D9ISP_AWB + AWB_GAIN_R, 0, 16),
	S(V4L2_CID_BLUE_BALANCE, 1, 0xffff, 1024, D9ISP_BLK_AWB, D9ISP_AWB + AWB_GAIN_B, 0, 16),
	B(D9ISP_CID_AWB_ENABLE, "AWB Enable", D9ISP_BLK_AWB, D9ISP_AWB + AWB_CTRL, 1),
	I(D9ISP_CID_AWB_GREEN,     "AWB Green Gain",     1, 0xffff, 1024, D9ISP_BLK_AWB, D9ISP_AWB + AWB_GAIN_G, 0, 16),
	I(D9ISP_CID_AWB_BLACK,     "AWB Black Level",    0, 1023, 0, D9ISP_BLK_AWB, D9ISP_AWB + AWB_BLACK, 0, 10),
	I(D9ISP_CID_AWB_SPEED,     "AWB Speed",          0, 7, 3, D9ISP_BLK_AWB, D9ISP_AWB + AWB_SPEED, 0, 3),
	I(D9ISP_CID_AWB_GAIN_MIN,  "AWB Gain Min",       1, 0xffff, 0x100, D9ISP_BLK_AWB, D9ISP_AWB + AWB_GAIN_LIMIT, 0, 16),
	I(D9ISP_CID_AWB_GAIN_MAX,  "AWB Gain Max",       1, 0xffff, 0x2000, D9ISP_BLK_AWB, D9ISP_AWB + AWB_GAIN_LIMIT, 16, 16),
	I(D9ISP_CID_AWB_THR_LOW,   "AWB Low Threshold",  0, 1023, 8, D9ISP_BLK_AWB, D9ISP_AWB + AWB_THRESH, 0, 10),
	I(D9ISP_CID_AWB_THR_HIGH,  "AWB High Threshold", 0, 1023, 999, D9ISP_BLK_AWB, D9ISP_AWB + AWB_THRESH, 16, 10),
	I(D9ISP_CID_AWB_MIN_COUNT, "AWB Min Count",      0, 0x7fffffff, 1024, D9ISP_BLK_AWB, D9ISP_AWB + AWB_MIN_COUNT, 0, 32),
	I(D9ISP_CID_AWB_ROI_X0,    "AWB ROI X0",         0, 0xffff, 0, D9ISP_BLK_AWB, D9ISP_AWB + AWB_ROI_X, 0, 16),
	I(D9ISP_CID_AWB_ROI_X1,    "AWB ROI X1",         0, 0xffff, 0xffff, D9ISP_BLK_AWB, D9ISP_AWB + AWB_ROI_X, 16, 16),
	I(D9ISP_CID_AWB_ROI_Y0,    "AWB ROI Y0",         0, 0xffff, 0, D9ISP_BLK_AWB, D9ISP_AWB + AWB_ROI_Y, 0, 16),
	I(D9ISP_CID_AWB_ROI_Y1,    "AWB ROI Y1",         0, 0xffff, 0xffff, D9ISP_BLK_AWB, D9ISP_AWB + AWB_ROI_Y, 16, 16),

	/* auto exposure (V4L2_CID_EXPOSURE_AUTO and the sensor switches have their own code) */
	{ V4L2_CID_EXPOSURE_AUTO, NULL, V4L2_CTRL_TYPE_MENU, 0, V4L2_EXPOSURE_MANUAL, V4L2_EXPOSURE_AUTO,
	  D9ISP_BLK_AE, 0, 0, 0 },
	B(D9ISP_CID_AE_ENABLE,     "AE Enable",          D9ISP_BLK_AE, D9ISP_AE + AE_CTRL, 1),
	B(D9ISP_CID_AE_USE_SENSOR, "AE Use Sensor",      D9ISP_BLK_AE, 0, 1),
	B(D9ISP_CID_AE_USE_AGAIN,  "AE Use Analog Gain", D9ISP_BLK_AE, 0, 1),
	I(D9ISP_CID_AE_TARGET,       "AE Target",           0, 1023, 256, D9ISP_BLK_AE, D9ISP_AE + AE_TARGET, 0, 10),
	I(D9ISP_CID_AE_TOLERANCE,    "AE Tolerance",        0, 0xffff, 8, D9ISP_BLK_AE, D9ISP_AE + AE_TARGET, 16, 16),
	I(D9ISP_CID_AE_SPEED,        "AE Speed",            0, 7, 2, D9ISP_BLK_AE, D9ISP_AE + AE_LOOP, 0, 3),
	I(D9ISP_CID_AE_PERIOD,       "AE Period",           1, 255, 1, D9ISP_BLK_AE, D9ISP_AE + AE_LOOP, 8, 8),
	I(D9ISP_CID_AE_SENSOR_DELAY, "AE Sensor Delay",     0, 255, 2, D9ISP_BLK_AE, D9ISP_AE + AE_LOOP, 16, 8),
	I(D9ISP_CID_AE_LINES,        "AE Manual Lines",     1, 0xffff, 1000, D9ISP_BLK_AE, D9ISP_AE + AE_LINES, 0, 16),
	I(D9ISP_CID_AE_AGAIN,        "AE Manual Analog Gain", 1, 0xffff, 1024, D9ISP_BLK_AE, D9ISP_AE + AE_AGAIN, 0, 16),
	I(D9ISP_CID_AE_DGAIN,        "AE Manual Digital Gain", 1, 0xffff, 1024, D9ISP_BLK_AE, D9ISP_AE + AE_DGAIN, 0, 16),
	I(D9ISP_CID_AE_DGAIN_MIN,    "AE Digital Gain Min", 1, 0xffff, 0x100, D9ISP_BLK_AE, D9ISP_AE + AE_DGAIN_LIMIT, 0, 16),
	I(D9ISP_CID_AE_DGAIN_MAX,    "AE Digital Gain Max", 1, 0xffff, 0x4000, D9ISP_BLK_AE, D9ISP_AE + AE_DGAIN_LIMIT, 16, 16),
	I(D9ISP_CID_AE_SAT_THR,      "AE Saturation Level", 0, 1023, 1015, D9ISP_BLK_AE, D9ISP_AE + AE_SAT, 0, 10),
	I(D9ISP_CID_AE_SAT_SHIFT,    "AE Saturation Shift", 0, 15, 6, D9ISP_BLK_AE, D9ISP_AE + AE_SAT, 16, 4),
	I(D9ISP_CID_AE_MIN_COUNT,    "AE Min Count",        0, 0x7fffffff, 1024, D9ISP_BLK_AE, D9ISP_AE + AE_MIN_COUNT, 0, 32),
	/*
	 * Off 2026-12-20 (review R5): minimum 0. REQ_TMO 0 waits for the driver's answer for ever: one lost answer froze
	 * AE (MEAN, CONVERGED). From 1 frame on a lost answer lapses and AE goes on.
	 * I(D9ISP_CID_AE_REQ_TIMEOUT,  "AE Request Timeout",  0, 255, 8, D9ISP_BLK_AE, D9ISP_AE + AE_REQ_TMO, 0, 8),
	 */
	I(D9ISP_CID_AE_REQ_TIMEOUT,  "AE Request Timeout",  1, 255, 8, D9ISP_BLK_AE, D9ISP_AE + AE_REQ_TMO, 0, 8),
	I(D9ISP_CID_AE_ROI_X0,       "AE ROI X0",           0, 0xffff, 0, D9ISP_BLK_AE, D9ISP_AE + AE_ROI_X, 0, 16),
	I(D9ISP_CID_AE_ROI_X1,       "AE ROI X1",           0, 0xffff, 0xffff, D9ISP_BLK_AE, D9ISP_AE + AE_ROI_X, 16, 16),
	I(D9ISP_CID_AE_ROI_Y0,       "AE ROI Y0",           0, 0xffff, 0, D9ISP_BLK_AE, D9ISP_AE + AE_ROI_Y, 0, 16),
	I(D9ISP_CID_AE_ROI_Y1,       "AE ROI Y1",           0, 0xffff, 0xffff, D9ISP_BLK_AE, D9ISP_AE + AE_ROI_Y, 16, 16),

	/* colour matrix cluster (order = isp->ccm_ctrl[]) */
	S(V4L2_CID_SATURATION, 0, 400, 100, D9ISP_BLK_CCM, 0, 0, 0),
	B(D9ISP_CID_CCM_ENABLE, "CCM Enable", D9ISP_BLK_CCM, 0, 1),
	I(D9ISP_CID_CCM_M(0, 0), "CCM M00", -32768, 32767, 1024, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(0, 1), "CCM M01", -32768, 32767, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(0, 2), "CCM M02", -32768, 32767, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(1, 0), "CCM M10", -32768, 32767, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(1, 1), "CCM M11", -32768, 32767, 1024, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(1, 2), "CCM M12", -32768, 32767, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(2, 0), "CCM M20", -32768, 32767, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(2, 1), "CCM M21", -32768, 32767, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_M(2, 2), "CCM M22", -32768, 32767, 1024, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_OFF_R, "CCM Offset R", -2048, 2047, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_OFF_G, "CCM Offset G", -2048, 2047, 0, D9ISP_BLK_CCM, 0, 0, 0),
	I(D9ISP_CID_CCM_OFF_B, "CCM Offset B", -2048, 2047, 0, D9ISP_BLK_CCM, 0, 0, 0),

	/* gamma: the AMD driver's names (red, blue, green) */
	I(D9ISP_CID_GAMMA_RED,   "Red Gamma Correction|1->0.1|10->1.0",   1, 40, 10, D9ISP_BLK_GAMMA, 0, 0, 0),
	I(D9ISP_CID_GAMMA_BLUE,  "Blue Gamma Correction|1->0.1|10->1.0",  1, 40, 10, D9ISP_BLK_GAMMA, 0, 0, 0),
	I(D9ISP_CID_GAMMA_GREEN, "Green Gamma Correction|1->0.1|10->1.0", 1, 40, 10, D9ISP_BLK_GAMMA, 0, 0, 0),

	/* sharpening */
	S(V4L2_CID_SHARPNESS, 0, 255, 64, D9ISP_BLK_SHARP, D9ISP_SHARP + SHARP_STRENGTH, 0, 8),
	I(D9ISP_CID_SHARP_THRESHOLD, "Sharp Threshold",    0, 1023, 4, D9ISP_BLK_SHARP, D9ISP_SHARP + SHARP_THRESH, 0, 10),
	I(D9ISP_CID_SHARP_LIMIT,     "Sharp Limit",        0, 1023, 64, D9ISP_BLK_SHARP, D9ISP_SHARP + SHARP_LIMIT, 0, 10),
	I(D9ISP_CID_SHARP_FLUSH,     "Sharp Flush Clocks", 0, 1048575, 98304, D9ISP_BLK_SHARP, D9ISP_SHARP + SHARP_FLUSH, 0, 20),
};

/* per-bit field registers whose bit is not the default 0 shift: DPC_CTRL bits and AWB/AE enable */
static u8 d9isp_cdef_shift(const struct d9isp_cdef *d)
{
	switch (d->id) {
	case D9ISP_CID_DPC_COLD:	return 1;
	case D9ISP_CID_DPC_PAIR:	return 2;
	default:			return d->shift;
	}
}

static const u32 d9isp_bypass_cid[D9ISP_BLK_COUNT] = {
	[D9ISP_BLK_DPC] = D9ISP_CID_DPC_BYPASS,	[D9ISP_BLK_LSC] = D9ISP_CID_LSC_BYPASS,
	[D9ISP_BLK_BNR] = D9ISP_CID_BNR_BYPASS,	[D9ISP_BLK_AWB] = D9ISP_CID_AWB_BYPASS,
	[D9ISP_BLK_AE] = D9ISP_CID_AE_BYPASS,	[D9ISP_BLK_CCM] = D9ISP_CID_CCM_BYPASS,
	[D9ISP_BLK_GAMMA] = D9ISP_CID_GAMMA_BYPASS, [D9ISP_BLK_SHARP] = D9ISP_CID_SHARP_BYPASS,
	[D9ISP_BLK_SCALER] = D9ISP_CID_SCALER_BYPASS,
};

static inline struct d9isp *ctrl_to_isp(struct v4l2_ctrl *ctrl)
{
	return container_of(ctrl->handler, struct d9isp, ctrls);
}

static void d9isp_field_write(struct d9isp *isp, const struct d9isp_cdef *d, s32 val)
{
	u8 shift = d9isp_cdef_shift(d);
	u32 mask = d->width >= 32 ? ~0u : GENMASK(shift + d->width - 1, shift);

	d9isp_reg_update(isp, d->reg, mask, (u32)val << shift);
}

/* colour matrix: S(saturation) x M in Q5.10, rows of S summing to 1 (configure_ccm.sh's formula), then COMMIT */
static void d9isp_ccm_write(struct d9isp *isp)
{
	static const s64 w[3] = { 2126, 7152, 722 };	/* luma weights x 10^4 */
	struct v4l2_ctrl **c = isp->ccm_ctrl;
	s64 sat = c[0]->val, s[3][3];
	unsigned int i, j, k;

	for (i = 0; i < 3; i++)
		for (j = 0; j < 3; j++)		/* S x 10^6 */
			s[i][j] = (i == j ? sat * 10000 : 0) + (100 - sat) * w[j];
	for (i = 0; i < 3; i++)
		for (j = 0; j < 3; j++) {
			s64 m = 0, q;

			for (k = 0; k < 3; k++)
				m += s[i][k] * c[2 + 3 * k + j]->val;
			/* round half away from zero */
			q = div_s64(m + (m >= 0 ? 500000 : -500000), 1000000);
			isp_wr(isp, D9ISP_CCM + CCM_M(3 * i + j), clamp_t(s64, q, -32768, 32767) & 0xffff);
		}
	for (i = 0; i < 3; i++)
		isp_wr(isp, D9ISP_CCM + CCM_OFF(i), c[11 + i]->val & 0xfff);
	isp_wr(isp, D9ISP_CCM + CCM_CTRL, c[1]->val);
	isp_wr(isp, D9ISP_CCM + CCM_COMMIT, 1);
}

/*
 * At remove: the matrix of the controls without the saturation product, so that the next probe (module reload),
 * which takes the hardware's matrix as the controls' default, starts from it and not from S x M (D10). Lock held.
 */
void d9isp_ccm_park(struct d9isp *isp)
{
	struct v4l2_ctrl **c = isp->ccm_ctrl;
	unsigned int i;

	if (!c[ARRAY_SIZE(isp->ccm_ctrl) - 1])
		return;
	for (i = 0; i < 9; i++)
		isp_wr(isp, D9ISP_CCM + CCM_M(i), c[2 + i]->val & 0xffff);
	for (i = 0; i < 3; i++)
		isp_wr(isp, D9ISP_CCM + CCM_OFF(i), c[11 + i]->val & 0xfff);
	isp_wr(isp, D9ISP_CCM + CCM_COMMIT, 1);
}

static int d9isp_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct d9isp *isp = ctrl_to_isp(ctrl);
	const struct d9isp_cdef *d = ctrl->priv;
	unsigned int c;

	switch (ctrl->id) {
	case V4L2_CID_SATURATION:	/* cluster master */
		d9isp_ccm_write(isp);
		return 0;
	case D9ISP_CID_BNR_STRENGTH:	/* cluster master */
		if (!isp->bnr_raw) {
			d9isp_bnr_model(isp);
			d9isp_bnr_write(isp);
		}
		return 0;
	case D9ISP_CID_GAMMA_RED:
	case D9ISP_CID_GAMMA_GREEN:
	case D9ISP_CID_GAMMA_BLUE:
		c = ctrl->id == D9ISP_CID_GAMMA_RED ? 0 : ctrl->id == D9ISP_CID_GAMMA_GREEN ? 1 : 2;
		d9isp_gamma_curve(isp->gamma_lut[c], ctrl->val);
		isp->gamma_custom = false;
		d9isp_gamma_write(isp);
		return 0;
	case D9ISP_CID_BAYER:
		if (isp->streaming) {
			u32 b = ctrl->val ? ctrl->val - 1 : d9isp_bayer_of_code(isp->fmt[0].code);

			isp_wr(isp, D9ISP_DMSC + DMSC_BAYER, b);
			d9isp_reg_update(isp, D9ISP_AWB + AWB_CTRL, AWB_CTRL_BAYER, FIELD_PREP(AWB_CTRL_BAYER, b));
			d9isp_af_bayer(isp, b);
		}
		return 0;
	case V4L2_CID_EXPOSURE_AUTO:
		d9isp_reg_update(isp, D9ISP_AE + AE_CTRL, AE_CTRL_AUTO,
				 ctrl->val == V4L2_EXPOSURE_AUTO ? AE_CTRL_AUTO : 0);
		return 0;
	case D9ISP_CID_AE_USE_SENSOR:
		isp->ae_use_sensor = ctrl->val;
		d9isp_ae_apply_bits(isp);
		return 0;
	case D9ISP_CID_AE_USE_AGAIN:
		isp->ae_use_again = ctrl->val;
		d9isp_ae_apply_bits(isp);
		return 0;
	}

	if (d && d->reg)
		d9isp_field_write(isp, d, ctrl->val);
	return 0;
}

static const struct v4l2_ctrl_ops d9isp_ctrl_ops = {
	.s_ctrl = d9isp_s_ctrl,
};

/* LSC cell width: one node column fetch per 16 beats, LX >= 4 + log2(PPC) (d9isp_lsc.v) */
static u32 d9isp_lsc_cell_x_min(struct d9isp *isp)
{
	return 4 + ilog2(isp->ppc);
}

/* defaults that depend on the device tree, the hardware and the bitstream */
static s64 d9isp_ctrl_default(struct d9isp *isp, const struct d9isp_cdef *d, u32 bypass_def, u32 black,
			      u32 gamma_def, u32 noise_b)
{
	unsigned int i;

	for (i = 0; i < D9ISP_BLK_COUNT; i++)
		if (d9isp_bypass_cid[i] == d->id)
			return !!(bypass_def & BIT(i));
	switch (d->id) {
	case D9ISP_CID_LSC_BLACK:
	case D9ISP_CID_BNR_BLACK:
	case D9ISP_CID_AWB_BLACK:
		return black;
	case D9ISP_CID_AE_SAT_THR:
		/*
		 * AE measures after AWB, which subtracts the black level without rescaling: a clipped pixel with gain 1.0
		 * (green) reaches AE as 1023 - black. The level sits 8 under that so clipped green counts as saturated
		 * (R2, review 2026-12-17; 1015 with black 0, as before).
		 */
		return black >= 1015 ? 0 : 1015 - black;
	case D9ISP_CID_BNR_NOISE_B:
		return noise_b;
	case D9ISP_CID_GAMMA_RED:
	case D9ISP_CID_GAMMA_GREEN:
	case D9ISP_CID_GAMMA_BLUE:
		return gamma_def;
	case D9ISP_CID_AE_LINES:	/* the bitstream's values out of reset */
		return clamp_t(u32, isp_rd(isp, D9ISP_AE + AE_LINES) & 0xffff, 1, 0xffff);
	case D9ISP_CID_LSC_CELL_X:
		return clamp_t(u32, isp_rd(isp, D9ISP_LSC + LSC_CELL) & 0xf, d9isp_lsc_cell_x_min(isp), 10);
	case D9ISP_CID_LSC_CELL_Y:
		return clamp_t(u32, (isp_rd(isp, D9ISP_LSC + LSC_CELL) >> 8) & 0xf, 3, 10);
	case D9ISP_CID_CCM_ENABLE:
		return isp_rd(isp, D9ISP_CCM + CCM_CTRL) & 1;
	}
	/* the colour matrix and offsets the bitstream starts with (calibrated IAS1 matrix, identity elsewhere) */
	if (d->id >= D9ISP_CID_CCM_M(0, 0) && d->id <= D9ISP_CID_CCM_M(2, 2))
		return (s16)isp_rd(isp, D9ISP_CCM + CCM_M(d->id - D9ISP_CID_CCM_M(0, 0)));
	if (d->id >= D9ISP_CID_CCM_OFF_R && d->id <= D9ISP_CID_CCM_OFF_B)
		return sign_extend32(isp_rd(isp, D9ISP_CCM + CCM_OFF(d->id - D9ISP_CID_CCM_OFF_R)), 11);
	return d->def;
}

static bool d9isp_cdef_present(struct d9isp *isp, const struct d9isp_cdef *d)
{
	return d->blk == D9ISP_BLK_DEMOSAIC || isp_has(isp, d->blk);
}

int d9isp_ctrls_init(struct d9isp *isp)
{
	struct device_node *np = isp->dev->of_node;
	struct v4l2_ctrl_handler *h = &isp->ctrls;
	u32 bypass_def = BIT(D9ISP_BLK_LSC) | BIT(D9ISP_BLK_BNR) | BIT(D9ISP_BLK_SHARP);
	u32 black = 0, gamma_def = 10, noise_b = 25;
	unsigned int i, nbnr = 0, nccm = 0;
	int ret;

	of_property_read_u32(np, "d9isp,bypass", &bypass_def);
	of_property_read_u32(np, "d9isp,black-level", &black);
	of_property_read_u32(np, "d9isp,gamma-default", &gamma_def);
	of_property_read_u32(np, "d9isp,bnr-noise-b", &noise_b);
	gamma_def = clamp(gamma_def, 1u, 40u);

	ret = v4l2_ctrl_handler_init(h, ARRAY_SIZE(d9isp_cdefs));
	if (ret)
		return ret;
	h->lock = &isp->lock;

	for (i = 0; i < ARRAY_SIZE(d9isp_cdefs); i++) {
		const struct d9isp_cdef *d = &d9isp_cdefs[i];
		struct v4l2_ctrl *ctrl;
		s64 def;

		if (!d9isp_cdef_present(isp, d))
			continue;
		/* after the check: some defaults are read from the block's registers (bus error if it is absent) */
		def = d9isp_ctrl_default(isp, d, bypass_def, black, gamma_def, noise_b);
		if (!d->name && d->type == V4L2_CTRL_TYPE_MENU) {
			ctrl = v4l2_ctrl_new_std_menu(h, &d9isp_ctrl_ops, d->id, d->max,
						      ~(BIT(V4L2_EXPOSURE_AUTO) | BIT(V4L2_EXPOSURE_MANUAL)), def);
		} else if (!d->name) {
			ctrl = v4l2_ctrl_new_std(h, &d9isp_ctrl_ops, d->id, d->min, d->max, 1, def);
		} else {
			struct v4l2_ctrl_config cfg = {
				.ops = &d9isp_ctrl_ops,
				.id = d->id,
				.name = d->name,
				.type = d->type,
				.min = d->min,
				.max = d->max,
				.step = d->type == V4L2_CTRL_TYPE_MENU ? 0 : 1,
				.def = def,
				.qmenu = d->menu,
			};

			if (d->id >= D9ISP_CID_GAMMA_RED && d->id <= D9ISP_CID_GAMMA_GREEN)
				cfg.flags = V4L2_CTRL_FLAG_SLIDER;
			if (d->id == D9ISP_CID_LSC_CELL_X)	/* what the RTL clamps CELL to (D6) */
				cfg.min = d9isp_lsc_cell_x_min(isp);
			cfg.def = clamp(cfg.def, cfg.min, cfg.max);
			ctrl = v4l2_ctrl_new_custom(h, &cfg, NULL);
		}
		if (!ctrl)
			continue;
		ctrl->priv = (void *)d;

		switch (d->id) {
		case D9ISP_CID_BAYER:		isp->bayer = ctrl; break;
		case V4L2_CID_EXPOSURE_AUTO:	isp->ae_auto = ctrl; break;
		case V4L2_CID_AUTO_WHITE_BALANCE: isp->awb_auto = ctrl; break;
		case D9ISP_CID_AE_MIN_COUNT:	isp->ae_min_count = ctrl; break;
		case D9ISP_CID_AWB_MIN_COUNT:	isp->awb_min_count = ctrl; break;
		case D9ISP_CID_AE_USE_SENSOR:	isp->ae_use_sensor = ctrl->val; break;
		case D9ISP_CID_AE_USE_AGAIN:	isp->ae_use_again = ctrl->val; break;
		case D9ISP_CID_GAMMA_RED:	isp->gamma_ctrl[0] = ctrl; break;
		case D9ISP_CID_GAMMA_GREEN:	isp->gamma_ctrl[1] = ctrl; break;
		case D9ISP_CID_GAMMA_BLUE:	isp->gamma_ctrl[2] = ctrl; break;
		}
		if (d->id == V4L2_CID_SATURATION || (d->id >= D9ISP_CID_CCM_ENABLE && d->id <= D9ISP_CID_CCM_OFF_B))
			isp->ccm_ctrl[nccm++] = ctrl;
		if (d->id >= D9ISP_CID_BNR_STRENGTH && d->id <= D9ISP_CID_BNR_BLACK)
			isp->bnr_ctrl[nbnr++] = ctrl;
	}
	d9isp_af_ctrls_init(isp);
	if (h->error) {
		ret = h->error;
		v4l2_ctrl_handler_free(h);
		return ret;
	}
	if (nccm == ARRAY_SIZE(isp->ccm_ctrl))
		v4l2_ctrl_cluster(nccm, isp->ccm_ctrl);
	if (nbnr == ARRAY_SIZE(isp->bnr_ctrl))
		v4l2_ctrl_cluster(nbnr, isp->bnr_ctrl);
	isp->sd.ctrl_handler = h;
	return 0;
}

/* ---- ioctls ---- */

/* the register windows of the bitstream (absent blocks: DECERR, never touched) */
static bool d9isp_reg_ok(struct d9isp *isp, u32 off)
{
	static const struct { u32 base, size; s8 blk; } win[] = {
		{ D9ISP_CSI2, 0x2000, D9ISP_BLK_CSI2RX }, { D9ISP_INFO, 0x100, -1 },
		{ D9ISP_DPC, 0x1000, D9ISP_BLK_DPC }, { D9ISP_LSC, 0x8000, D9ISP_BLK_LSC },
		{ D9ISP_BNR, 0x1000, D9ISP_BLK_BNR }, { D9ISP_AWB, 0x1000, D9ISP_BLK_AWB },
		{ D9ISP_AE, 0x1000, D9ISP_BLK_AE }, { D9ISP_DMSC, 0x10000, D9ISP_BLK_DEMOSAIC },
		{ D9ISP_CCM, 0x1000, D9ISP_BLK_CCM }, { D9ISP_GAMMA, 0x10000, D9ISP_BLK_GAMMA },
		{ D9ISP_SHARP, 0x1000, D9ISP_BLK_SHARP }, { D9ISP_FB, 0x10000, D9ISP_BLK_FRMBUF },
		{ D9ISP_AF, 0x1000, D9ISP_BLK_AF }, { D9ISP_SCL, 0x40000, D9ISP_BLK_SCALER },
	};
	unsigned int i;

	if (off & 3)
		return false;
	for (i = 0; i < ARRAY_SIZE(win); i++)
		if (off >= win[i].base && off < win[i].base + win[i].size)
			return win[i].blk < 0 || isp_has(isp, win[i].blk);
	return false;
}

static void d9isp_info(struct d9isp *isp, struct d9isp_info *info)
{
	memset(info, 0, sizeof(*info));
	info->id = isp_rd(isp, D9ISP_INFO + INFO_ID);
	info->version = isp->version;
	info->config = isp->config;
	info->max_cols = isp->max_cols;
	info->ppc = isp->ppc;
	info->obpc = isp->obpc;
	info->lanes = isp->lanes;
	info->present = isp->present;
	info->base = lower_32_bits(isp->phys);
	if (isp->sensor)
		strscpy(info->sensor, isp->sensor->name, sizeof(info->sensor));
}

long d9isp_ioctl(struct d9isp *isp, unsigned int cmd, void *arg)
{
	long ret = 0;
	unsigned int c, i;
	/*
	 * isp->lock is also the control handler's lock and v4l2_ctrl_find() takes it:
	 * find the controls before locking (fix 2026-12-20, S_BYPASS / S_LSC deadlocked).
	 */
	struct v4l2_ctrl *byp_ctrl[D9ISP_BLK_COUNT] = { };
	struct v4l2_ctrl *cx = NULL, *cy = NULL, *cb = NULL;

	if (cmd == D9ISP_IOC_S_LSC) {
		cx = v4l2_ctrl_find(&isp->ctrls, D9ISP_CID_LSC_CELL_X);
		cy = v4l2_ctrl_find(&isp->ctrls, D9ISP_CID_LSC_CELL_Y);
		cb = v4l2_ctrl_find(&isp->ctrls, D9ISP_CID_LSC_BLACK);
	} else if (cmd == D9ISP_IOC_S_BYPASS) {
		for (i = 0; i < D9ISP_BLK_COUNT; i++)
			if (d9isp_bypass_cid[i])
				byp_ctrl[i] = v4l2_ctrl_find(&isp->ctrls, d9isp_bypass_cid[i]);
	}

	mutex_lock(&isp->lock);
	switch (cmd) {
	case D9ISP_IOC_G_INFO:
		d9isp_info(isp, arg);
		break;
	case D9ISP_IOC_G_STATUS:
		d9isp_status(isp, arg);
		break;

	case D9ISP_IOC_S_LSC: {
		struct d9isp_lsc_table *t = arg;
		/* Off 2026-12-20: deadlock, isp->lock held; found before mutex_lock above
		 * struct v4l2_ctrl *cx = v4l2_ctrl_find(&isp->ctrls, D9ISP_CID_LSC_CELL_X);
		 * struct v4l2_ctrl *cy = v4l2_ctrl_find(&isp->ctrls, D9ISP_CID_LSC_CELL_Y);
		 * struct v4l2_ctrl *cb = v4l2_ctrl_find(&isp->ctrls, D9ISP_CID_LSC_BLACK);
		 */

		if (!isp_has(isp, D9ISP_BLK_LSC) || !cx || !cy || !cb) {
			ret = -ENOTTY;
			break;
		}
		if (t->cell_x < cx->minimum || t->cell_x > 10 || t->cell_y < 3 || t->cell_y > 10 || t->black > 1023) {
			ret = -EINVAL;
			break;
		}
		*isp->lsc = *t;
		d9isp_lsc_write(isp, t);
		isp->lsc_loaded = true;
		__v4l2_ctrl_s_ctrl(cx, t->cell_x);
		__v4l2_ctrl_s_ctrl(cy, t->cell_y);
		__v4l2_ctrl_s_ctrl(cb, t->black);
		break;
	}
	case D9ISP_IOC_G_LSC:
		if (!isp_has(isp, D9ISP_BLK_LSC)) {
			ret = -ENOTTY;
			break;
		}
		*(struct d9isp_lsc_table *)arg = *isp->lsc;
		break;

	case D9ISP_IOC_S_BNR: {
		struct d9isp_bnr_tables *t = arg;

		if (!isp_has(isp, D9ISP_BLK_BNR)) {
			ret = -ENOTTY;
			break;
		}
		if (t->raw == D9ISP_BNR_MODEL) {
			/* back to the tables of the noise model controls */
			isp->bnr_raw = false;
			d9isp_bnr_model(isp);
		} else {
			memcpy(isp->bnr_weight, t->weight, 16);
			memcpy(isp->bnr_scale, t->scale, 16);
			isp->bnr_raw = true;
		}
		d9isp_bnr_write(isp);
		break;
	}
	case D9ISP_IOC_G_BNR: {
		struct d9isp_bnr_tables *t = arg;

		memset(t, 0, sizeof(*t));
		memcpy(t->weight, isp->bnr_weight, 16);
		memcpy(t->scale, isp->bnr_scale, 16);
		t->raw = isp->bnr_raw;
		break;
	}

	case D9ISP_IOC_S_GAMMA_LUT: {
		struct d9isp_gamma_lut *l = arg;

		for (c = 0; c < 3; c++)
			for (i = 0; i < GAMMA_ENTRIES; i++)
				isp->gamma_lut[c][i] = min_t(u16, l->lut[c][i], GAMMA_ENTRIES - 1);
		isp->gamma_custom = true;
		d9isp_gamma_write(isp);
		break;
	}
	case D9ISP_IOC_G_GAMMA_LUT:
		memcpy(((struct d9isp_gamma_lut *)arg)->lut, isp->gamma_lut, sizeof(isp->gamma_lut));
		break;

	case D9ISP_IOC_S_BYPASS: {
		struct d9isp_bypass *b = arg;

		for (i = 0; i < D9ISP_BLK_COUNT; i++) {
			struct v4l2_ctrl *ctrl;

			if (!(b->mask & BIT(i)) || !d9isp_bypass_cid[i])
				continue;
			/* Off 2026-12-20: deadlock, isp->lock held
			 * ctrl = v4l2_ctrl_find(&isp->ctrls, d9isp_bypass_cid[i]);
			 */
			ctrl = byp_ctrl[i];
			if (ctrl)
				__v4l2_ctrl_s_ctrl(ctrl, !!(b->bypass & BIT(i)));
		}
		break;
	}
	case D9ISP_IOC_G_BYPASS: {
		struct d9isp_bypass *b = arg;

		memset(b, 0, sizeof(*b));
		b->mask = D9ISP_BYPASS_BLOCKS & isp->present;
		d9isp_bypass_get(isp, &b->bypass, &b->active);
		break;
	}

	case D9ISP_IOC_REG_READ:
	case D9ISP_IOC_REG_WRITE: {
		struct d9isp_reg *r = arg;

		if (!capable(CAP_SYS_ADMIN)) {
			ret = -EPERM;
			break;
		}
		if (!d9isp_reg_ok(isp, r->offset)) {
			ret = -EINVAL;
			break;
		}
		if (cmd == D9ISP_IOC_REG_READ) {
			r->value = isp_rd(isp, r->offset);
		} else {
			unsigned long flags;

			spin_lock_irqsave(&isp->reg_lock, flags);
			isp_wr(isp, r->offset, r->value);
			spin_unlock_irqrestore(&isp->reg_lock, flags);
		}
		break;
	}

	case D9ISP_IOC_CLR_ERRORS:
		isp->csi_isr_seen = 0;
		isp->csi_errors = 0;
		isp->csi_dropped = 0;
		/* writer flags and longest stall (P5, 2026-12-20; ignored by older writers) */
		if (isp_has(isp, D9ISP_BLK_FRMBUF))
			isp_wr(isp, D9ISP_FB + FB_STATUS, BIT(31) | 0x3f);
		break;

	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&isp->lock);
	return ret;
}
