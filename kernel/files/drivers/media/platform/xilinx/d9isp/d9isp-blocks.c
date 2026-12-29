// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: pixel blocks - demosaic, gamma LUT, scaler (stream start / stop), lens shading table, Bayer noise
 * reduction tables, bypass, status
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * Demosaic, gamma and scaler sequences follow AMD's xilinx-demosaic.c, xilinx-gamma.c and xilinx-vpss-scaler.c
 * (Copyright (C) 2017 - 2025 Xilinx, Inc. / Advanced Micro Devices, Inc.), minus what the d9ISP cores ignore (the
 * scaler's phase tables, more than 6 taps). The gamma curves are computed instead of AMD's table header: the same
 * values, out = round(1023 * (in / 1023) ^ (N / 10)), in integer arithmetic.
 */

#include <linux/delay.h>
#include <linux/iopoll.h>
#include <linux/math64.h>

#include "d9isp.h"
#include "d9isp-scaler-coeff.h"

/* ---- bypass ---- */

u32 d9isp_bypass_reg(unsigned int blk)
{
	switch (blk) {
	case D9ISP_BLK_DPC:	return D9ISP_DPC + D9ISP_BYPASS_REG;
	case D9ISP_BLK_LSC:	return D9ISP_LSC + D9ISP_BYPASS_REG;
	case D9ISP_BLK_BNR:	return D9ISP_BNR + D9ISP_BYPASS_REG;
	case D9ISP_BLK_AWB:	return D9ISP_AWB + D9ISP_BYPASS_REG;
	case D9ISP_BLK_AE:	return D9ISP_AE + D9ISP_BYPASS_REG;
	case D9ISP_BLK_CCM:	return D9ISP_CCM + D9ISP_BYPASS_REG;
	case D9ISP_BLK_GAMMA:	return D9ISP_GAMMA + D9ISP_BYPASS_REG;
	case D9ISP_BLK_SHARP:	return D9ISP_SHARP + D9ISP_BYPASS_REG;
	case D9ISP_BLK_SCALER:	return D9ISP_SCL + SCL_V + D9ISP_BYPASS_REG;
	default:		return 0;
	}
}

void d9isp_bypass_get(struct d9isp *isp, u32 *req, u32 *active)
{
	unsigned int blk;

	*req = 0;
	*active = 0;
	for (blk = 0; blk < D9ISP_BLK_COUNT; blk++) {
		u32 v;

		if (!(D9ISP_BYPASS_BLOCKS & BIT(blk)) || !isp_has(isp, blk))
			continue;
		v = isp_rd(isp, d9isp_bypass_reg(blk));
		if (v & BIT(0))
			*req |= BIT(blk);
		if (v & D9ISP_BYPASS_ACTIVE)
			*active |= BIT(blk);
	}
}

/* ---- Bayer phase: 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR ---- */

u32 d9isp_bayer_of_code(u32 code)
{
	switch (code) {
	case MEDIA_BUS_FMT_SGRBG8_1X8:
	case MEDIA_BUS_FMT_SGRBG10_1X10:
	case MEDIA_BUS_FMT_SGRBG12_1X12:
		return 1;
	case MEDIA_BUS_FMT_SGBRG8_1X8:
	case MEDIA_BUS_FMT_SGBRG10_1X10:
	case MEDIA_BUS_FMT_SGBRG12_1X12:
		return 2;
	case MEDIA_BUS_FMT_SBGGR8_1X8:
	case MEDIA_BUS_FMT_SBGGR10_1X10:
	case MEDIA_BUS_FMT_SBGGR12_1X12:
		return 3;
	default:
		return 0;
	}
}

/* ---- gamma ---- */

/* round(2^(-2^-k) * 2^32), k = 1..32 */
static const u32 d9isp_exp2_frac[32] = {
	0xb504f334, 0xd744fccb, 0xeac0c6e8, 0xf5257d15, 0xfa83b2db, 0xfd3e0c0d, 0xfe9e115c, 0xff4ecb59,
	0xffa75652, 0xffd3a752, 0xffe9d2b3, 0xfff4e91c, 0xfffa747f, 0xfffd3a3b, 0xfffe9d1d, 0xffff4e8e,
	0xffffa747, 0xffffd3a3, 0xffffe9d2, 0xfffff4e9, 0xfffffa74, 0xfffffd3a, 0xfffffe9d, 0xffffff4f,
	0xffffffa7, 0xffffffd4, 0xffffffea, 0xfffffff5, 0xfffffffa, 0xfffffffd, 0xffffffff, 0xffffffff,
};

/* round(M * (in / M) ^ (n / 10)), M = 1023: -log2 by repeated squaring, then 2^-e from the table above */
static u16 d9isp_gamma_entry(u32 in, u32 n)
{
	const u32 m = GAMMA_ENTRIES - 1;
	u64 x, y, l, e, r;
	u32 frac = 0, nrm = 0, ip, f;
	int b, k;

	if (in == 0 || in >= m || n == 10)
		return min(in, m);
	x = div_u64((u64)in << 32, m);
	while (x < (1ULL << 31)) {
		x <<= 1;
		nrm++;
	}
	y = x;
	for (b = 1; b <= 32; b++) {
		y = (y * y) >> 31;
		if (y >= (2ULL << 31)) {
			y >>= 1;
			frac |= 1U << (32 - b);
		}
	}
	l = ((u64)(nrm + 1) << 32) - frac;
	e = div_u64(l * n, 10);
	ip = e >> 32;
	f = e & 0xffffffff;
	r = 1ULL << 32;
	for (k = 1; k <= 32; k++)
		if (f & (1U << (32 - k)))
			r = (r * d9isp_exp2_frac[k - 1]) >> 32;
	r = ip >= 40 ? 0 : r >> ip;
	return (r * m + (1ULL << 31)) >> 32;
}

void d9isp_gamma_curve(u16 *lut, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < GAMMA_ENTRIES; i++)
		lut[i] = d9isp_gamma_entry(i, n);
}

/*
 * The tables are write-only and survive the core's reset. A word write waits for a clock without a pixel in the
 * LUT's address stage, so while streaming this takes up to a line time per word: sleepable context only.
 */
void d9isp_gamma_write(struct d9isp *isp)
{
	unsigned int c, i;

	for (c = 0; c < 3; c++)
		for (i = 0; i < GAMMA_ENTRIES / 2; i++)
			isp_wr(isp, D9ISP_GAMMA + GAMMA_LUT(c) + 4 * i,
			       isp->gamma_lut[c][2 * i] | (u32)isp->gamma_lut[c][2 * i + 1] << 16);
}

/* ---- lens shading ---- */

/*
 * Cores before P10 (2026-12-20): the gain table is write-only and used at once (no shadow): with processing on, a load
 * would tear a frame, so switch to bypass for it while frames flow. Since P10 (STATUS SHADOW) the table goes to the
 * other bank and takes effect whole at the next frame start; written whole and in order, as here.
 */
int d9isp_lsc_write(struct d9isp *isp, const struct d9isp_lsc_table *t)
{
	u32 byp = isp_rd(isp, D9ISP_LSC + D9ISP_BYPASS_REG), v;
	bool shadow = isp_rd(isp, D9ISP_LSC + LSC_STATUS) & LSC_ST_SHADOW;
	unsigned int p, i, j;

	if (shadow)
		byp |= BIT(0);		/* P10: no bypass to take, none to undo below */
	if (!(byp & BIT(0)) && isp->streaming) {
		isp_wr(isp, D9ISP_LSC + D9ISP_BYPASS_REG, 1);
		if (readl_poll_timeout(isp->base + D9ISP_LSC + D9ISP_BYPASS_REG, v, v & D9ISP_BYPASS_ACTIVE, 1000,
				       500000))
			dev_warn(isp->dev, "LSC: bypass not taken, loading the table anyway\n");
	}
	isp_wr(isp, D9ISP_LSC + LSC_CELL, (t->cell_x & 0xf) | (t->cell_y & 0xf) << 8);
	isp_wr(isp, D9ISP_LSC + LSC_BLACK, t->black & 0x3ff);
	for (p = 0; p < 4; p++)
		for (i = 0; i < 32; i++)
			for (j = 0; j < 32; j++)
				isp_wr(isp, D9ISP_LSC + LSC_GAIN(p, i, j), t->gain[p][i][j]);
	isp_wr(isp, D9ISP_LSC + LSC_STATUS, 1);
	if (!(byp & BIT(0)))
		isp_wr(isp, D9ISP_LSC + D9ISP_BYPASS_REG, 0);
	return 0;
}

/* ---- Bayer noise reduction: tables from the noise model (configure_bnr.sh's formulas) ---- */

/* round(exp(-(i / 5)^2) * 65536) */
static const u32 d9isp_bnr_exp[16] = {
	65536, 62966, 55847, 45723, 34557, 24109, 15527, 9231, 5066, 2567, 1200, 518, 207, 76, 26, 8,
};

void d9isp_bnr_model(struct d9isp *isp)
{
	u32 strength = isp->bnr_ctrl[0]->val, width = isp->bnr_ctrl[1]->val;
	u32 na = isp->bnr_ctrl[2]->val, nb = isp->bnr_ctrl[3]->val, black = isp->bnr_ctrl[4]->val;
	unsigned int i;

	for (i = 0; i < 16; i++) {
		s32 lvl = (s32)(i * 64 + 32) - (s32)black;
		u64 var100 = na + (u64)nb * max(lvl, 0);	/* variance x 100 */
		u32 s = max_t(u32, int_sqrt64(var100 << 16), 640);	/* sigma x 10 x 256, at least 0.25 */
		u32 sc = DIV_ROUND_CLOSEST_ULL(64000ULL * 256, (u64)max(width, 1u) * s);

		isp->bnr_weight[i] = min_t(u32, (strength * d9isp_bnr_exp[i] + 32768) >> 16, 255);
		isp->bnr_scale[i] = min_t(u32, sc, 255);
	}
}

void d9isp_bnr_write(struct d9isp *isp)
{
	unsigned int j;

	if (!isp_has(isp, D9ISP_BLK_BNR))
		return;
	for (j = 0; j < 4; j++) {
		const u8 *w = &isp->bnr_weight[4 * j], *s = &isp->bnr_scale[4 * j];

		isp_wr(isp, D9ISP_BNR + BNR_WEIGHT(j), w[0] | w[1] << 8 | w[2] << 16 | (u32)w[3] << 24);
		isp_wr(isp, D9ISP_BNR + BNR_SCALE(j), s[0] | s[1] << 8 | s[2] << 16 | (u32)s[3] << 24);
	}
}

/* ---- scaler ---- */

static const s16 (*d9isp_scl_select(u32 in, u32 out))[D9ISP_SCL_TAPS]
{
	u32 ratio;

	if (out >= in)
		return d9isp_scl_lanczos2;
	ratio = in * 10 / out;
	if (ratio > 35)
		return d9isp_scl_sr4;
	if (ratio > 25)
		return d9isp_scl_sr3;
	if (ratio > 15)
		return d9isp_scl_sr2;
	return d9isp_scl_sr1p2;
}

static void d9isp_scl_coeff(struct d9isp *isp, u32 base, const s16 (*t)[D9ISP_SCL_TAPS])
{
	unsigned int i, j;

	for (i = 0; i < D9ISP_SCL_PHASES; i++)
		for (j = 0; j < D9ISP_SCL_TAPS / 2; j++)
			isp_wr(isp, D9ISP_SCL + base + SCL_COEFF + 4 * (i * D9ISP_SCL_TAPS / 2 + j),
			       (u16)t[i][2 * j] | (u32)(u16)t[i][2 * j + 1] << 16);
}

static void d9isp_pulse(struct gpio_desc *g)
{
	if (!g)
		return;
	gpiod_set_value_cansleep(g, 1);
	udelay(2);
	gpiod_set_value_cansleep(g, 0);
	udelay(2);
}

/* datapath out of reset, no frames yet (AMD xscaler_reset) */
void d9isp_scaler_init(struct d9isp *isp)
{
	isp_wr(isp, D9ISP_SCL + SCL_GPIO, SCL_GPIO_AXIS);
}

static void d9isp_scaler_start(struct d9isp *isp)
{
	const struct v4l2_mbus_framefmt *in = &isp->fmt[0], *out = &isp->fmt[1];
	u32 mode_out;

	switch (out->code) {
	case MEDIA_BUS_FMT_VUY8_1X24:
	case MEDIA_BUS_FMT_VUY10_1X30:
		mode_out = SCL_MODE_YUV444;
		break;
	case MEDIA_BUS_FMT_UYVY8_1X16:
	case MEDIA_BUS_FMT_UYVY10_1X20:
		mode_out = SCL_MODE_YUV422;
		break;
	case MEDIA_BUS_FMT_VYYUYY8_1X24:
	case MEDIA_BUS_FMT_VYYUYY10_4X20:
		mode_out = SCL_MODE_YUV420;
		break;
	default:
		mode_out = SCL_MODE_RGB;
	}

	isp_wr(isp, D9ISP_SCL + SCL_GPIO, SCL_GPIO_AXIS);

	isp_wr(isp, D9ISP_SCL + SCL_V + SCLV_HEIGHTIN, in->height);
	isp_wr(isp, D9ISP_SCL + SCL_V + SCLV_WIDTH, in->width);
	isp_wr(isp, D9ISP_SCL + SCL_V + SCLV_HEIGHTOUT, out->height);
	isp_wr(isp, D9ISP_SCL + SCL_V + SCLV_LINERATE, div_u64((u64)in->height << 16, out->height));
	isp_wr(isp, D9ISP_SCL + SCL_V + SCLV_COLORMODE, SCL_MODE_RGB);

	isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_HEIGHT, out->height);
	isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_WIDTHIN, in->width);
	isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_WIDTHOUT, out->width);
	isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_COLORMODE, SCL_MODE_RGB);
	isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_PIXELRATE, div_u64((u64)in->width << 16, out->width));
	isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_COLORMODEOUT, mode_out);
	/*
	 * standard YCbCr: BT.709 when the capture format asks for it, else BT.601; full range (JFIF) unless the format
	 * asks for limited range (try_fmt allows it only with CFG_CSC_LIM, 2026-12-20)
	 */
	/* Off 2026-12-20 (limited range): isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_CSC_MATRIX, isp->pix.ycbcr_enc ==
	 *	V4L2_YCBCR_ENC_709 ? SCL_MATRIX_BT709 : SCL_MATRIX_BT601); */
	if (isp->pix.quantization == V4L2_QUANTIZATION_LIM_RANGE)
		isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_CSC_MATRIX, isp->pix.ycbcr_enc == V4L2_YCBCR_ENC_709 ?
		       SCL_MATRIX_BT709_LIM : SCL_MATRIX_BT601_LIM);
	else
		isp_wr(isp, D9ISP_SCL + SCL_H + SCLH_CSC_MATRIX, isp->pix.ycbcr_enc == V4L2_YCBCR_ENC_709 ?
		       SCL_MATRIX_BT709 : SCL_MATRIX_BT601);

	/* the tables survive resets, but are cheap; nothing reads them while the core is stopped */
	d9isp_scl_coeff(isp, SCL_V, d9isp_scl_select(in->height, out->height));
	d9isp_scl_coeff(isp, SCL_H, d9isp_scl_select(in->width, out->width));

	isp_wr(isp, D9ISP_SCL + SCL_H + HLS_CTRL, HLS_START | HLS_AUTO);
	isp_wr(isp, D9ISP_SCL + SCL_V + HLS_CTRL, HLS_START | HLS_AUTO);
	isp_wr(isp, D9ISP_SCL + SCL_GPIO, SCL_GPIO_AXIS | SCL_GPIO_VIDEO);
}

static void d9isp_scaler_stop(struct d9isp *isp)
{
	d9isp_pulse(isp->rst_scl);
	d9isp_scaler_init(isp);
}

/* ---- the pipeline, sink pad to source pad (called with isp->lock held, before the sensor starts) ---- */

int d9isp_pipe_start(struct d9isp *isp)
{
	const struct v4l2_mbus_framefmt *in = &isp->fmt[0];
	u32 bayer = isp->bayer->val ? isp->bayer->val - 1 : d9isp_bayer_of_code(in->code);
	u32 area;
	int ret;

	/* downstream first: every core waits for a frame start once started */
	d9isp_scaler_start(isp);

	isp_wr(isp, D9ISP_GAMMA + GAMMA_WIDTH, in->width);
	isp_wr(isp, D9ISP_GAMMA + GAMMA_HEIGHT, in->height);
	isp_wr(isp, D9ISP_GAMMA + GAMMA_FORMAT, 0);
	isp_wr(isp, D9ISP_GAMMA + HLS_CTRL, HLS_START | HLS_AUTO);

	isp_wr(isp, D9ISP_DMSC + DMSC_WIDTH, in->width);
	isp_wr(isp, D9ISP_DMSC + DMSC_HEIGHT, in->height);
	isp_wr(isp, D9ISP_DMSC + DMSC_BAYER, bayer);
	isp_wr(isp, D9ISP_DMSC + HLS_CTRL, HLS_START | HLS_AUTO);

	d9isp_reg_update(isp, D9ISP_AWB + AWB_CTRL, AWB_CTRL_BAYER, FIELD_PREP(AWB_CTRL_BAYER, bayer));

	/*
	 * The first frame after a start can be a fragment of a few lines. Auto exposure took it for a dark picture and
	 * doubled the gain, and white balance followed the clipped frames after it: a green picture for two seconds.
	 * So a frame needs 1/256 of its pixels to count (of each color for AWB), or more if the control asks for it.
	 */
	area = in->width * in->height;
	if (isp->ae_min_count)
		isp_wr(isp, D9ISP_AE + AE_MIN_COUNT, max_t(u32, isp->ae_min_count->val, area / 256));
	if (isp->awb_min_count)
		isp_wr(isp, D9ISP_AWB + AWB_MIN_COUNT, max_t(u32, isp->awb_min_count->val, area / 1024));

	/* clear the "lines late" flags the previous stop left */
	if (isp_has(isp, D9ISP_BLK_DPC))
		isp_wr(isp, D9ISP_DPC + DPC_STATUS, 3);
	if (isp_has(isp, D9ISP_BLK_BNR))
		isp_wr(isp, D9ISP_BNR + BNR_STATUS, 3);
	if (isp_has(isp, D9ISP_BLK_SHARP))
		isp_wr(isp, D9ISP_SHARP + SHARP_STATUS, 3);

	ret = d9isp_csi2_start(isp);
	if (ret)
		d9isp_pipe_stop(isp);
	return ret;
}

void d9isp_pipe_stop(struct d9isp *isp)
{
	d9isp_csi2_stop(isp);

	isp_wr(isp, D9ISP_DMSC + HLS_CTRL, 0);
	d9isp_pulse(isp->rst_dmsc);
	isp_wr(isp, D9ISP_GAMMA + HLS_CTRL, 0);
	d9isp_pulse(isp->rst_gamma);
	d9isp_scaler_stop(isp);
}

/* ---- status snapshot ---- */

void d9isp_status(struct d9isp *isp, struct d9isp_status *st)
{
	unsigned int i;
	u32 v;

	memset(st, 0, sizeof(*st));
	st->streaming = isp->streaming;
	d9isp_bypass_get(isp, &st->bypass_req, &st->bypass_active);

	st->csi2_isr_seen = isp->csi_isr_seen;
	st->csi2_frames = isp->csi_frames;
	st->csi2_errors = isp->csi_errors;
	st->csi2_lines_dropped = isp->csi_dropped;
	if (isp_has(isp, D9ISP_BLK_CSI2RX)) {
		st->csi2_csr = isp_rd(isp, D9ISP_CSI2 + CSI_CSR);
		st->csi2_vc0_info = isp_rd(isp, D9ISP_CSI2 + CSI_VCINF1(0));
		st->csi2_vc0_dt = isp_rd(isp, D9ISP_CSI2 + CSI_VCINF2(0)) & 0x3f;
	}

	if (isp_has(isp, D9ISP_BLK_DPC)) {
		st->dpc_hot = isp_rd(isp, D9ISP_DPC + DPC_HOT_CNT);
		st->dpc_cold = isp_rd(isp, D9ISP_DPC + DPC_COLD_CNT);
		st->dpc_frames = isp_rd(isp, D9ISP_DPC + DPC_FRAMES);
		st->dpc_size = isp_rd(isp, D9ISP_DPC + DPC_SIZE);
		st->dpc_late = !!(isp_rd(isp, D9ISP_DPC + DPC_STATUS) & BIT(1));
	}
	if (isp_has(isp, D9ISP_BLK_LSC)) {
		st->lsc_frames = isp_rd(isp, D9ISP_LSC + LSC_FRAMES);
		st->lsc_size = isp_rd(isp, D9ISP_LSC + LSC_SIZE);
	}
	if (isp_has(isp, D9ISP_BLK_BNR)) {
		st->bnr_changed = isp_rd(isp, D9ISP_BNR + BNR_CHANGED);
		st->bnr_frames = isp_rd(isp, D9ISP_BNR + BNR_FRAMES);
		st->bnr_size = isp_rd(isp, D9ISP_BNR + BNR_SIZE);
		st->bnr_late = !!(isp_rd(isp, D9ISP_BNR + BNR_STATUS) & BIT(1));
	}

	for (i = 0; i < 3; i++) {
		st->awb_gain[i] = isp_rd(isp, D9ISP_AWB + AWB_CUR_GAIN(i)) & 0xffff;
		st->awb_mean[i] = isp_rd(isp, D9ISP_AWB + AWB_MEAN(i));
		st->awb_count[i] = isp_rd(isp, D9ISP_AWB + AWB_COUNT(i));
	}
	st->awb_frames = isp_rd(isp, D9ISP_AWB + AWB_FRAMES);
	st->awb_size = isp_rd(isp, D9ISP_AWB + AWB_SIZE);

	st->ae_mean = isp_rd(isp, D9ISP_AE + AE_MEAN);
	st->ae_count = isp_rd(isp, D9ISP_AE + AE_COUNT);
	st->ae_sat_count = isp_rd(isp, D9ISP_AE + AE_SAT_COUNT);
	st->ae_lines = isp_rd(isp, D9ISP_AE + AE_CUR_LINES) & 0xffff;
	st->ae_again = isp_rd(isp, D9ISP_AE + AE_CUR_AGAIN) & 0xffff;
	st->ae_dgain = isp_rd(isp, D9ISP_AE + AE_CUR_DGAIN) & 0xffff;
	st->ae_exposure = isp_rd(isp, D9ISP_AE + AE_EXPOSURE);
	st->ae_converged = !!(isp_rd(isp, D9ISP_AE + AE_STATUS) & AE_ST_CONVERGED);
	st->ae_frames = isp_rd(isp, D9ISP_AE + AE_FRAMES);
	st->ae_size = isp_rd(isp, D9ISP_AE + AE_SIZE);
	v = isp_rd(isp, D9ISP_AE + AE_REQ_STAT);
	st->ae_requests = v & 0xffff;
	st->ae_lapsed = (v >> 16) & 0xff;
	st->ae_answered = isp->ae.answers;
	st->ae_syncs = isp->ae.syncs;
	st->ae_errors = isp->ae.errors;
	st->ae_last_error = isp->ae.last_err;
	v = isp_rd(isp, D9ISP_AE + AE_LLIM);
	st->ae_lines_min = v & 0xffff;
	st->ae_lines_max = v >> 16;
	v = isp_rd(isp, D9ISP_AE + AE_AGLIM);
	st->ae_again_min = v & 0xffff;
	st->ae_again_max = v >> 16;

	for (i = 0; i < 9; i++)
		st->ccm_matrix[i] = (s32)isp_rd(isp, D9ISP_CCM + CCM_CUR_M(i));
	for (i = 0; i < 3; i++)
		st->ccm_offset[i] = (s32)isp_rd(isp, D9ISP_CCM + CCM_CUR_OFF(i));
	st->ccm_frames = isp_rd(isp, D9ISP_CCM + CCM_FRAMES);

	if (isp_has(isp, D9ISP_BLK_SHARP)) {
		st->sharp_changed = isp_rd(isp, D9ISP_SHARP + SHARP_CHANGED);
		st->sharp_frames = isp_rd(isp, D9ISP_SHARP + SHARP_FRAMES);
		st->sharp_size = isp_rd(isp, D9ISP_SHARP + SHARP_SIZE);
		st->sharp_late = !!(isp_rd(isp, D9ISP_SHARP + SHARP_STATUS) & BIT(1));
	}
	st->scaler_dropped = isp_rd(isp, D9ISP_SCL + SCL_V + SCLV_DROPPED);

	st->frames = isp->frames;
	st->frames_dropped = isp->dropped;

	/* 2026-12-20: writer status (P5) and the AE mean after the digital gain (R1); 0 on older bitstreams */
	st->ae_mean_out = isp_rd(isp, D9ISP_AE + AE_MEAN_OUT);
	if (isp_has(isp, D9ISP_BLK_FRMBUF)) {
		st->fb_status = isp_rd(isp, D9ISP_FB + FB_STATUS);
		st->fb_last = isp_rd(isp, D9ISP_FB + FB_LAST);
		st->fb_stall = isp_rd(isp, D9ISP_FB + FB_STALL);
	}
	d9isp_af_fill_status(isp, st);
	st->fb_errors = isp->fb_bad;
	st->fb_overflows = isp->fb_overflows;
}

void d9isp_bypass_set(struct d9isp *isp, u32 mask, u32 bypass)
{
	unsigned int blk;

	for (blk = 0; blk < D9ISP_BLK_COUNT; blk++)
		if ((mask & D9ISP_BYPASS_BLOCKS & BIT(blk)) && isp_has(isp, blk))
			isp_wr(isp, d9isp_bypass_reg(blk), !!(bypass & BIT(blk)));
}
