// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: auto exposure sensor control (d9isp_ae) and the shared register helper
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * Taken over from the stand-alone d9isp-ae driver (drivers/media/platform/xilinx/d9isp-ae.c), unchanged in what it
 * does; only the sensor now comes from the media graph (the subdev bound on the ISP's input port) instead of a
 * "sensor" phandle:
 *
 * The FPGA block takes the statistics of every frame, runs the exposure loop and splits the exposure into sensor
 * integration lines, sensor analog gain and a residual digital gain it applies itself. It does not talk to the
 * sensor: when lines or analog gain change it posts a request (REQ, REQ_AGAIN) and raises its interrupt. The driver
 * answers the request:
 *  - the lines are clamped to the sensor driver's V4L2_CID_EXPOSURE range, the analog gain (Q6.10) is rounded down
 *    to a V4L2_CID_ANALOGUE_GAIN code of the sensor (sensor table below);
 *  - APPLY tells the block what the sensor gets (it works out its residual digital gain from that);
 *  - both controls are set on the sensor subdev, inside the sensor's grouped parameter hold while it streams.
 * The sensor driver stays the only I2C master of the sensor: its controls always hold the values in effect and it
 * writes them again whenever it reprograms the sensor (stream start, mode change).
 *
 * On every frame interrupt the driver keeps the block's line and gain limits (LLIM, AGLIM) on the sensor controls'
 * ranges and tells it through SYNC when the sensor's exposure or gain is no longer what the driver last set.
 */

#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>

#include "d9isp.h"

/* Sony / CCS "global" analogue gain (IMX519 0x0204): gain = 1024 / (1024 - code), code 0 .. 960 = 1.0 .. 16.0 */
static u32 sony_gain_of(s64 code)
{
	return (1 << 20) / (1024 - clamp_t(s64, code, 0, 1023));
}

static s64 sony_code_of(u32 gain)
{
	return 1024 - DIV_ROUND_UP(1 << 20, max_t(u32, gain, AE_GAIN_ONE));
}

/*
 * AR1335 global_gain analog part (ar1335.c V4L2_CID_ANALOGUE_GAIN, 0x305E bits [6:0]): code = coarse << 4 | fine,
 * gain = 2^(coarse - 1) * (1 + fine / 16), coarse 1 .. 3 (code 0x10 .. 0x3f = 1.0 .. 7.75)
 */
static u32 ar1335_gain_of(s64 code)
{
	u32 c = clamp_t(s64, code, 0x10, 0x3f) >> 4, f = code & 15;

	return (AE_GAIN_ONE + 64 * f) << (c - 1);
}

static s64 ar1335_code_of(u32 gain)
{
	if (gain >= 0x1000)
		return 0x30 | min_t(u32, (gain - 0x1000) >> 8, 15);
	if (gain >= 0x800)
		return 0x20 | ((gain - 0x800) >> 7);
	if (gain >= 0x400)
		return 0x10 | ((gain - 0x400) >> 6);
	return 0x10;
}

const struct d9isp_ae_sensor d9isp_ae_sensors[] = {
	{ "sony,imx519",   "imx519", 0x0104, sony_gain_of,   sony_code_of },
	{ "onsemi,ar1335", "ar1335", 0x0104, ar1335_gain_of, ar1335_code_of },
};
const unsigned int d9isp_ae_num_sensors = ARRAY_SIZE(d9isp_ae_sensors);

static inline u32 ae_rd(struct d9isp *isp, u32 reg)
{
	return isp_rd(isp, D9ISP_AE + reg);
}

static inline void ae_wr(struct d9isp *isp, u32 reg, u32 val)
{
	isp_wr(isp, D9ISP_AE + reg, val);
}

/* read-modify-write of a register that an IRQ thread or another control also writes */
void d9isp_reg_update(struct d9isp *isp, u32 off, u32 mask, u32 val)
{
	unsigned long flags;

	spin_lock_irqsave(&isp->reg_lock, flags);
	isp_wr(isp, off, (isp_rd(isp, off) & ~mask) | (val & mask));
	spin_unlock_irqrestore(&isp->reg_lock, flags);
}

static u32 d9isp_ae_gain_q10(struct d9isp_ae *ae, s64 code)
{
	return min_t(u32, ae->sens->gain_of(code), AE_GAIN_MAX);
}

/* APPLY / SYNC word {gain, lines}: lines are 16 bits there, more would run into the gain (D8) */
static u32 d9isp_ae_word(u32 gain, s64 lines)
{
	return (gain << 16) | clamp_t(s64, lines, 0, 0xffff);
}

/* sensor control ranges -> LLIM / AGLIM (written when they changed). Called with the sensor's control lock held. */
static void d9isp_ae_limits(struct d9isp *isp, s64 *emin, s64 *emax, s64 *gmin, s64 *gmax)
{
	struct d9isp_ae *ae = &isp->ae;
	u32 llim, aglim;

	*emin = ae->exposure->minimum;
	*emax = ae->exposure->maximum;
	if (ae->again) {
		*gmin = ae->again->minimum;
		*gmax = ae->again->maximum;
	}

	llim = FIELD_PREP(GENMASK(31, 16), clamp_t(s64, *emax, 1, 0xffff)) | clamp_t(s64, *emin, 1, 0xffff);
	if (llim != ae->llim) {
		ae_wr(isp, AE_LLIM, llim);
		ae->llim = llim;
	}
	if (ae->again) {
		aglim = (d9isp_ae_gain_q10(ae, *gmax) << 16) | d9isp_ae_gain_q10(ae, *gmin);
		if (aglim != ae->aglim) {
			ae_wr(isp, AE_AGLIM, aglim);
			ae->aglim = aglim;
		}
	}
}

static int d9isp_ae_hold(struct d9isp_ae *ae, u8 on)
{
	u8 buf[3] = { ae->sens->hold_reg >> 8, ae->sens->hold_reg & 0xff, on };
	int ret = i2c_master_send(ae->client, buf, sizeof(buf));

	return ret == sizeof(buf) ? 0 : (ret < 0 ? ret : -EIO);
}

/* a sensor request: clamp / round, answer (APPLY), set the sensor. Called with the sensor's control lock held. */
static void d9isp_ae_answer(struct d9isp *isp, u32 req)
{
	struct d9isp_ae *ae = &isp->ae;
	s64 emin, emax, gmin = 0, gmax = 0, code = 0;
	u32 lines, gain;
	bool set_gain, hold;
	int pm, ret, ret2;

	d9isp_ae_limits(isp, &emin, &emax, &gmin, &gmax);
	lines = clamp_t(s64, FIELD_GET(AE_REQ_LINES, req), emin, emax);
	set_gain = ae->again && (req & AE_REQ_GAIN);
	if (set_gain)
		code = clamp(ae->sens->code_of(ae_rd(isp, AE_REQ_AGAIN) & 0xffff), gmin, gmax);
	else if (ae->again)
		code = ae->again->cur.val;
	gain = ae->again ? d9isp_ae_gain_q10(ae, code) : AE_GAIN_ONE;

	/* the answer first: the block finishes its update while the sensor is written */
	ae_wr(isp, AE_APPLY, d9isp_ae_word(gain, lines));

	/*
	 * The sensor driver writes its controls only while the sensor is powered (else it keeps them for the next
	 * stream start); the hold needs the same. Without runtime PM (-EINVAL) the sensor is always powered.
	 */
	pm = pm_runtime_get_if_in_use(&ae->client->dev);
	hold = ae->sens->hold_reg && (pm > 0 || pm == -EINVAL);
	ret = hold ? d9isp_ae_hold(ae, 1) : 0;
	ret2 = __v4l2_ctrl_s_ctrl(ae->exposure, lines);
	if (!ret2 && set_gain)
		ret2 = __v4l2_ctrl_s_ctrl(ae->again, code);
	if (hold) {
		int r = d9isp_ae_hold(ae, 0);

		ret = ret ?: r;
	}
	if (pm > 0)
		pm_runtime_put(&ae->client->dev);

	/* what the block now believes; if a control write failed, the next frame's check finds the difference */
	ae->answers++;
	ae->lines = lines;
	ae->code = code;
	ret = ret2 ?: ret;
	if (ret) {
		ae->errors++;
		ae->last_err = ret;
		dev_warn_ratelimited(isp->dev, "sensor write failed (%d): lines %u, gain code %lld\n", ret, lines,
				     code);
	}
}

/*
 * Frame interrupt: limits, and SYNC when the sensor's controls changed without us (the sensor driver clamped the
 * exposure to a new mode's range, a user set a control). Called with the sensor's control lock held.
 */
static void d9isp_ae_frame(struct d9isp *isp)
{
	struct d9isp_ae *ae = &isp->ae;
	s64 emin, emax, gmin, gmax;
	u32 lines, code;

	d9isp_ae_limits(isp, &emin, &emax, &gmin, &gmax);
	lines = ae->exposure->cur.val;
	code = ae->again ? ae->again->cur.val : 0;
	if (lines == ae->lines && code == ae->code)
		return;
	ae_wr(isp, AE_SYNC, d9isp_ae_word(ae->again ? d9isp_ae_gain_q10(ae, code) : AE_GAIN_ONE, lines));
	dev_dbg(isp->dev, "sync: lines %u -> %u, gain code %u -> %u\n", ae->lines, lines, ae->code, code);
	ae->lines = lines;
	ae->code = code;
	ae->syncs++;
}

irqreturn_t d9isp_ae_irq(int irq, void *data)
{
	struct d9isp *isp = data;
	struct d9isp_ae *ae = &isp->ae;
	u32 st = ae_rd(isp, AE_STATUS), req = ae_rd(isp, AE_REQ);

	if (!(req & AE_REQ_PENDING) && !(st & AE_ST_FRAME))
		return IRQ_NONE;
	if (st & AE_ST_FRAME)
		ae_wr(isp, AE_STATUS, AE_ST_FRAME);

	mutex_lock(&isp->lock);
	/* no sensor control (or being unbound): the block posts nothing with SENSOR off; frames for auto focus only */
	if (!isp->ae_active)
		goto focus;

	/*
	 * Everything under the sensor's control lock (its driver's mutex): ranges and values cannot change meanwhile,
	 * and no register write of the sensor driver itself (stream start, mode table) lands inside the hold. A
	 * request is answered first; its answer also brings the block up to date, so no SYNC then.
	 */
	v4l2_ctrl_lock(ae->exposure);
	if (req & AE_REQ_PENDING)
		d9isp_ae_answer(isp, req);
	else
		d9isp_ae_frame(isp);
	v4l2_ctrl_unlock(ae->exposure);
focus:
	if (st & AE_ST_FRAME)
		d9isp_af_frame(isp);
	mutex_unlock(&isp->lock);
	return IRQ_HANDLED;
}

/* AE CTRL: the driver's bits from the bound sensor and the user's AE_USE_SENSOR / AE_USE_AGAIN controls */
void d9isp_ae_apply_bits(struct d9isp *isp)
{
	u32 bits = 0;

	if (isp->ae_active) {
		bits = AE_CTRL_IRQ | AE_CTRL_REQ_IRQ;
		if (isp->ae_use_sensor)
			bits |= AE_CTRL_SENSOR;
		if (isp->ae_use_sensor && isp->ae_use_again && isp->ae.again)
			bits |= AE_CTRL_AGAIN;
	}
	if (isp->af.lens && (isp->present & BIT(D9ISP_BLK_AF)))	/* auto focus runs on the same frame interrupt */
		bits |= AE_CTRL_IRQ;
	isp->ae_drv_bits = bits;
	d9isp_reg_update(isp, D9ISP_AE + AE_CTRL, AE_CTRL_SENSOR | AE_CTRL_REQ_IRQ | AE_CTRL_IRQ | AE_CTRL_AGAIN,
			 bits);
}

/* the sensor subdev was bound: take its exposure / gain controls (mutex held) */
int d9isp_ae_bind(struct d9isp *isp, struct v4l2_subdev *sensor)
{
	struct d9isp_ae *ae = &isp->ae;
	struct device_node *np = sensor->dev ? sensor->dev->of_node : NULL;
	s64 emin, emax, gmin = 0, gmax = 0;
	unsigned int i;

	memset(ae, 0, sizeof(*ae));
	for (i = 0; np && i < d9isp_ae_num_sensors; i++)
		if (of_device_is_compatible(np, d9isp_ae_sensors[i].compatible))
			ae->sens = &d9isp_ae_sensors[i];
	if (!ae->sens) {
		dev_info(isp->dev, "%s: no gain table here, auto exposure with digital gain only\n", sensor->name);
		return 0;
	}
	ae->client = i2c_verify_client(sensor->dev);
	if (!ae->client || !sensor->ctrl_handler) {
		dev_info(isp->dev, "%s: not an I2C subdev with controls, digital gain only\n", sensor->name);
		ae->sens = NULL;
		return 0;
	}
	ae->exposure = v4l2_ctrl_find(sensor->ctrl_handler, V4L2_CID_EXPOSURE);
	if (!ae->exposure) {
		dev_info(isp->dev, "%s has no exposure control, digital gain only\n", sensor->name);
		ae->sens = NULL;
		return 0;
	}
	ae->again = v4l2_ctrl_find(sensor->ctrl_handler, V4L2_CID_ANALOGUE_GAIN);
	if (!ae->again)
		dev_info(isp->dev, "%s has no analog gain control: lines and FPGA digital gain only\n", sensor->name);

	/* limits, then the sensor's values in effect (SYNC) */
	v4l2_ctrl_lock(ae->exposure);
	d9isp_ae_limits(isp, &emin, &emax, &gmin, &gmax);
	ae->lines = ae->exposure->cur.val;
	ae->code = ae->again ? ae->again->cur.val : 0;
	ae_wr(isp, AE_SYNC, d9isp_ae_word(ae->again ? d9isp_ae_gain_q10(ae, ae->code) : AE_GAIN_ONE, ae->lines));
	v4l2_ctrl_unlock(ae->exposure);

	ae_wr(isp, AE_STATUS, AE_ST_FRAME);
	isp->ae_active = true;
	d9isp_ae_apply_bits(isp);

	dev_info(isp->dev, "sensor %s (%s): lines %lld..%lld, analog gain %s%u..%u/1024, now %u lines, code %u\n",
		 dev_name(&ae->client->dev), ae->sens->name, emin, emax, ae->again ? "" : "(none) ",
		 ae->aglim & 0xffff, ae->aglim >> 16, ae->lines, ae->code);
	return 0;
}

/* the sensor goes away: digital gain only from here on, no more requests or interrupts (mutex held) */
void d9isp_ae_unbind(struct d9isp *isp)
{
	isp->ae_active = false;
	d9isp_ae_apply_bits(isp);
	/* the sensor's client and controls go with it (ae_status reads the client, D9); the counters stay */
	isp->ae.sens = NULL;
	isp->ae.client = NULL;
	isp->ae.exposure = NULL;
	isp->ae.again = NULL;
}
