// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP auto exposure: sensor control for the d9ISP FPGA auto exposure block (d9isp_ae)
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * The FPGA block takes the statistics of every frame, runs the exposure loop and splits the exposure into
 * sensor integration lines, sensor analog gain and a residual digital gain it applies itself. It does not talk
 * to the sensor: when lines or analog gain change it posts a request (REQ, REQ_AGAIN) and raises its interrupt.
 * This driver answers the request:
 *  - the lines are clamped to the sensor driver's V4L2_CID_EXPOSURE range, the analog gain (Q6.10) is rounded
 *    down to a V4L2_CID_ANALOGUE_GAIN code of the sensor (sensor table below);
 *  - APPLY tells the block what the sensor gets (it works out its residual digital gain from that);
 *  - both controls are set on the sensor subdev, inside the sensor's grouped parameter hold while it streams.
 * The sensor driver stays the only I2C master of the sensor: its controls always hold the values in effect and
 * it writes them again whenever it reprograms the sensor (stream start, mode change).
 *
 * On every frame interrupt (CTRL.IRQ) the driver keeps the block's line and gain limits (LLIM, AGLIM) on the
 * sensor controls' ranges (a mode change moves them; the block then splits its exposure again) and tells it
 * through SYNC when the sensor's exposure or gain is no longer what the driver last set: the sensor driver clamps
 * the exposure at a mode change, a user sets a control. At probe it writes the limits and SYNC, then switches
 * CTRL.SENSOR, REQ_IRQ, IRQ and AGAIN on (SENSOR, REQ_IRQ and IRQ off at removal). Everything else (enable, auto,
 * target, loop) stays with user space (register writes, e.g. a board's camera setup script).
 *
 * Device tree:
 *	ae@80000000 {
 *		compatible = "d9isp,ae-2.0";
 *		reg = <0x0 0x80000000 0x0 0x1000>;
 *		interrupts = <0 89 4>;
 *		sensor = <&camera0>;	// the I2C sensor node whose stream the block measures
 *	};
 *
 * Register map: d9ISP docs/ISP_AE_AWB.md.
 */

#include <linux/bitfield.h>
#include <linux/device.h>
#include <linux/i2c.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-subdev.h>

#define AE_CTRL			0x00
#define  AE_CTRL_SENSOR		BIT(2)
#define  AE_CTRL_REQ_IRQ	BIT(3)
#define  AE_CTRL_IRQ		BIT(4)
#define  AE_CTRL_AGAIN		BIT(6)
#define AE_STATUS		0x04
#define  AE_ST_FRAME		BIT(0)
#define AE_LLIM			0x14	/* [15:0] min lines, [31:16] max lines */
#define AE_REQ			0x2c	/* [15:0] lines, [16] analog gain requested, [31] pending */
#define  AE_REQ_LINES		GENMASK(15, 0)
#define  AE_REQ_GAIN		BIT(16)
#define  AE_REQ_PENDING		BIT(31)
#define AE_REQ_AGAIN		0x30	/* [15:0] analog gain, Q6.10 */
#define AE_APPLY		0x34	/* [15:0] lines, [31:16] analog gain, Q6.10 */
#define AE_AGLIM		0x3c	/* [15:0] min analog gain, [31:16] max, Q6.10 */
#define AE_REQ_STAT		0x5c	/* [15:0] requests, [23:16] lapsed */
#define AE_SYNC			0x70	/* [15:0] lines, [31:16] analog gain, Q6.10: values in effect, no answer */
#define AE_ID			0x7c
#define  AE_ID_V2		0x41455f32	/* "AE_2" */

#define AE_GAIN_ONE		1024	/* Q6.10 */
#define AE_GAIN_MAX		0xffff

/*
 * Sensor table: analog gain code (V4L2_CID_ANALOGUE_GAIN value) <-> gain Q6.10, and the CCS grouped parameter hold
 * register (0: none). code_of() rounds down; codes increase with the gain.
 */
struct d9isp_ae_sensor {
	const char *compatible;
	const char *name;
	u16 hold_reg;
	u32 (*gain_of)(s64 code);
	s64 (*code_of)(u32 gain);
};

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

static const struct d9isp_ae_sensor d9isp_ae_sensors[] = {
	{ "sony,imx519",   "imx519", 0x0104, sony_gain_of,   sony_code_of },
	{ "onsemi,ar1335", "ar1335", 0x0104, ar1335_gain_of, ar1335_code_of },
};

struct d9isp_ae {
	struct device *dev;
	void __iomem *base;
	const struct d9isp_ae_sensor *sens;
	struct i2c_client *client;
	struct v4l2_subdev *sd;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *again;	/* NULL: lines only */
	u32 llim, aglim;		/* last limits written */
	u32 lines, code;		/* what the block was last told (APPLY or SYNC) */
	/* sysfs "status" */
	u32 answers, syncs, errors;
	int last_err;
};

static inline u32 ae_rd(struct d9isp_ae *ae, u32 reg)
{
	return readl(ae->base + reg);
}

static inline void ae_wr(struct d9isp_ae *ae, u32 reg, u32 val)
{
	writel(val, ae->base + reg);
}

static u32 d9isp_ae_gain_q10(struct d9isp_ae *ae, s64 code)
{
	return min_t(u32, ae->sens->gain_of(code), AE_GAIN_MAX);
}

/*
 * Sensor control ranges -> LLIM / AGLIM (written when they changed, e.g. after a mode change). Called with the
 * sensor's control handler lock held (one handler, and lock, for both controls).
 */
static void d9isp_ae_limits(struct d9isp_ae *ae, s64 *emin, s64 *emax, s64 *gmin, s64 *gmax)
{
	u32 llim, aglim;

	*emin = ae->exposure->minimum;
	*emax = ae->exposure->maximum;
	if (ae->again) {
		*gmin = ae->again->minimum;
		*gmax = ae->again->maximum;
	}

	llim = FIELD_PREP(GENMASK(31, 16), clamp_t(s64, *emax, 1, 0xffff)) |
	       clamp_t(s64, *emin, 1, 0xffff);
	if (llim != ae->llim) {
		ae_wr(ae, AE_LLIM, llim);
		ae->llim = llim;
	}
	if (ae->again) {
		aglim = (d9isp_ae_gain_q10(ae, *gmax) << 16) | d9isp_ae_gain_q10(ae, *gmin);
		if (aglim != ae->aglim) {
			ae_wr(ae, AE_AGLIM, aglim);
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
static void d9isp_ae_answer(struct d9isp_ae *ae, u32 req)
{
	s64 emin, emax, gmin = 0, gmax = 0, code = 0;
	u32 lines, gain;
	bool set_gain, hold;
	int pm, ret, ret2;

	d9isp_ae_limits(ae, &emin, &emax, &gmin, &gmax);
	lines = clamp_t(s64, FIELD_GET(AE_REQ_LINES, req), emin, emax);
	set_gain = ae->again && (req & AE_REQ_GAIN);
	if (set_gain)
		code = clamp(ae->sens->code_of(ae_rd(ae, AE_REQ_AGAIN) & 0xffff), gmin, gmax);
	else if (ae->again)
		code = ae->again->cur.val;
	gain = ae->again ? d9isp_ae_gain_q10(ae, code) : AE_GAIN_ONE;

	/* the answer first: the block finishes its update while the sensor is written */
	ae_wr(ae, AE_APPLY, (gain << 16) | lines);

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
		dev_warn_ratelimited(ae->dev, "sensor write failed (%d): lines %u, gain code %lld\n", ret, lines,
				     code);
	}
}

/*
 * Frame interrupt: limits, and SYNC when the sensor's controls changed without us (the sensor driver clamped the
 * exposure to a new mode's range, a user set a control). Called with the sensor's control lock held.
 */
static void d9isp_ae_frame(struct d9isp_ae *ae)
{
	s64 emin, emax, gmin, gmax;
	u32 lines, code;

	d9isp_ae_limits(ae, &emin, &emax, &gmin, &gmax);
	lines = ae->exposure->cur.val;
	code = ae->again ? ae->again->cur.val : 0;
	if (lines == ae->lines && code == ae->code)
		return;
	ae_wr(ae, AE_SYNC, ((ae->again ? d9isp_ae_gain_q10(ae, code) : AE_GAIN_ONE) << 16) | lines);
	dev_dbg(ae->dev, "sync: lines %u -> %u, gain code %u -> %u\n", ae->lines, lines, ae->code, code);
	ae->lines = lines;
	ae->code = code;
	ae->syncs++;
}

static irqreturn_t d9isp_ae_irq(int irq, void *data)
{
	struct d9isp_ae *ae = data;
	u32 st = ae_rd(ae, AE_STATUS), req = ae_rd(ae, AE_REQ);

	if (!(req & AE_REQ_PENDING) && !(st & AE_ST_FRAME))
		return IRQ_NONE;
	if (st & AE_ST_FRAME)
		ae_wr(ae, AE_STATUS, AE_ST_FRAME);

	/*
	 * Everything under the sensor's control lock (its driver's mutex): ranges and values cannot change meanwhile,
	 * and no register write of the sensor driver itself (stream start, mode table) lands inside the hold. A
	 * request is answered first; its answer also brings the block up to date, so no SYNC then.
	 */
	v4l2_ctrl_lock(ae->exposure);
	if (req & AE_REQ_PENDING)
		d9isp_ae_answer(ae, req);
	else
		d9isp_ae_frame(ae);
	v4l2_ctrl_unlock(ae->exposure);
	return IRQ_HANDLED;
}

static ssize_t status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct d9isp_ae *ae = dev_get_drvdata(dev);
	u32 st = ae_rd(ae, AE_REQ_STAT);

	return sysfs_emit(buf, "sensor %s %s, lines %u, gain code %u, requests %u, answered %u, lapsed %u, syncs %u, "
			  "errors %u (last %d)\n", ae->sens->name, dev_name(&ae->client->dev), ae->lines, ae->code,
			  st & 0xffff, ae->answers, (st >> 16) & 0xff, ae->syncs, ae->errors, ae->last_err);
}
static DEVICE_ATTR_RO(status);

static struct attribute *d9isp_ae_attrs[] = {
	&dev_attr_status.attr,
	NULL
};
ATTRIBUTE_GROUPS(d9isp_ae);

static void d9isp_ae_put_client(void *data)
{
	put_device(data);
}

static int d9isp_ae_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np;
	struct d9isp_ae *ae;
	s64 emin, emax, gmin = 0, gmax = 0;
	u32 id, ctrl;
	int irq, ret, i;

	ae = devm_kzalloc(dev, sizeof(*ae), GFP_KERNEL);
	if (!ae)
		return -ENOMEM;
	ae->dev = dev;

	ae->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ae->base))
		return PTR_ERR(ae->base);
	id = ae_rd(ae, AE_ID);
	if (id != AE_ID_V2)
		return dev_err_probe(dev, -ENODEV, "ID %08x, not a d9isp_ae with sensor requests (%08x)\n", id,
				     AE_ID_V2);

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	/* the sensor: bound I2C device with a V4L2 subdev */
	np = of_parse_phandle(dev->of_node, "sensor", 0);
	if (!np)
		return dev_err_probe(dev, -EINVAL, "no sensor phandle\n");
	for (i = 0; i < ARRAY_SIZE(d9isp_ae_sensors); i++)
		if (of_device_is_compatible(np, d9isp_ae_sensors[i].compatible))
			ae->sens = &d9isp_ae_sensors[i];
	if (!ae->sens) {
		ret = dev_err_probe(dev, -ENODEV, "sensor %pOF has no gain table here\n", np);
		of_node_put(np);
		return ret;
	}
	ae->client = of_find_i2c_device_by_node(np);
	of_node_put(np);
	if (!ae->client)
		return dev_err_probe(dev, -EPROBE_DEFER, "sensor I2C device not there yet\n");
	ret = devm_add_action_or_reset(dev, d9isp_ae_put_client, &ae->client->dev);
	if (ret)
		return ret;
	if (!device_is_bound(&ae->client->dev))
		return dev_err_probe(dev, -EPROBE_DEFER, "sensor driver not bound yet\n");
	ae->sd = i2c_get_clientdata(ae->client);
	if (!ae->sd || !ae->sd->ctrl_handler)
		return dev_err_probe(dev, -ENODEV, "%s: no V4L2 subdev with controls\n",
				     dev_name(&ae->client->dev));
	/* unbinding the sensor driver unbinds this one first: ae->sd and its controls stay valid while bound */
	if (!device_link_add(dev, &ae->client->dev, DL_FLAG_AUTOREMOVE_CONSUMER))
		dev_warn(dev, "no device link to %s\n", dev_name(&ae->client->dev));

	ae->exposure = v4l2_ctrl_find(ae->sd->ctrl_handler, V4L2_CID_EXPOSURE);
	if (!ae->exposure)
		return dev_err_probe(dev, -ENODEV, "%s has no exposure control\n", dev_name(&ae->client->dev));
	ae->again = v4l2_ctrl_find(ae->sd->ctrl_handler, V4L2_CID_ANALOGUE_GAIN);
	if (!ae->again)
		dev_info(dev, "%s has no analog gain control: lines and FPGA digital gain only\n",
			 dev_name(&ae->client->dev));

	/* limits, then the sensor's values in effect (SYNC) */
	v4l2_ctrl_lock(ae->exposure);
	d9isp_ae_limits(ae, &emin, &emax, &gmin, &gmax);
	ae->lines = ae->exposure->cur.val;
	ae->code = ae->again ? ae->again->cur.val : 0;
	ae_wr(ae, AE_SYNC, ((ae->again ? d9isp_ae_gain_q10(ae, ae->code) : AE_GAIN_ONE) << 16) | ae->lines);
	v4l2_ctrl_unlock(ae->exposure);

	platform_set_drvdata(pdev, ae);
	ret = devm_request_threaded_irq(dev, irq, NULL, d9isp_ae_irq, IRQF_ONESHOT, dev_name(dev), ae);
	if (ret)
		return dev_err_probe(dev, ret, "irq %d\n", irq);

	ae_wr(ae, AE_STATUS, AE_ST_FRAME);
	ctrl = ae_rd(ae, AE_CTRL) & ~AE_CTRL_AGAIN;
	ctrl |= AE_CTRL_SENSOR | AE_CTRL_REQ_IRQ | AE_CTRL_IRQ | (ae->again ? AE_CTRL_AGAIN : 0);
	ae_wr(ae, AE_CTRL, ctrl);

	dev_info(dev, "sensor %s (%s): lines %lld..%lld, analog gain %s%u..%u/1024, now %u lines, code %u\n",
		 dev_name(&ae->client->dev), ae->sens->name, emin, emax, ae->again ? "" : "(none) ",
		 ae->aglim & 0xffff, ae->aglim >> 16, ae->lines, ae->code);
	return 0;
}

static void d9isp_ae_remove(struct platform_device *pdev)
{
	struct d9isp_ae *ae = platform_get_drvdata(pdev);

	/* digital gain only from here on; no more requests or interrupts */
	ae_wr(ae, AE_CTRL, ae_rd(ae, AE_CTRL) & ~(AE_CTRL_SENSOR | AE_CTRL_REQ_IRQ | AE_CTRL_IRQ));
}

static const struct of_device_id d9isp_ae_of_match[] = {
	{ .compatible = "d9isp,ae-2.0" },
	{ }
};
MODULE_DEVICE_TABLE(of, d9isp_ae_of_match);

static struct platform_driver d9isp_ae_driver = {
	.driver = {
		.name = "d9isp-ae",
		.of_match_table = d9isp_ae_of_match,
		.dev_groups = d9isp_ae_groups,
	},
	.probe = d9isp_ae_probe,
	.remove = d9isp_ae_remove,
};
module_platform_driver(d9isp_ae_driver);

MODULE_AUTHOR("Dmitriy Ivashin");
MODULE_DESCRIPTION("d9ISP auto exposure sensor control");
MODULE_LICENSE("GPL");
