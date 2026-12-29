// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: unified V4L2 driver for one d9isp_top pipeline
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * One device tree node covers the pipeline's 1 MB register window (docs/ISP_TOP.md). The driver makes one media
 * device of it:
 *
 *	sensor -> "<base>.d9isp" (subdev: pad 0 raw Bayer from the sensor, pad 1 scaled output)
 *	       -> "<base>.d9isp video_cap" (video capture node, the frame buffer writer)
 *
 * It replaces the AMD drivers that ran the register-compatible d9ISP cores one by one (MIPI CSI-2 RX subsystem,
 * v_demosaic, v_gamma_lut, VPSS scaler, v_frmbuf_wr + the xlnx,video composite driver), the d9isp-ae driver and the
 * uio nodes of the d9ISP's own blocks. Every block's settings are V4L2 controls; tables, statistics, the bypass set
 * and raw register access are ioctls (include/uapi/linux/d9isp.h).
 *
 * Device tree:
 *	d9isp_ias1: d9isp@b0400000 {
 *		compatible = "d9isp,isp-1.0";
 *		reg = <0x0 0xb0400000 0x0 0x100000>;
 *		interrupts = <0 89 4>, <0 90 4>, <0 95 4>;
 *		interrupt-names = "csi2rx", "frmbuf", "ae";
 *		clocks = <&zynqmp_clk 71>, <&misc_clk_0>, <&misc_clk_1>;
 *		demosaic-reset-gpios = <&gpio 81 1>;	// the cores' own resets (EMIO), active low
 *		gamma-reset-gpios = <&gpio 82 1>;
 *		scaler-reset-gpios = <&gpio 80 1>;
 *		fb-reset-gpios = <&gpio 79 1>;
 *		memory-region = <&psmem_multimedia>;	// capture buffers
 *		xlnx,csi-pxl-format = <0x2b>;		// RAW10 (fixed in the bitstream)
 *		d9isp,black-level = <42>;		// AWB, LSC, BNR black level
 *		d9isp,gamma-default = <6>;		// gamma controls' default, in^0.6
 *		d9isp,bypass = <0x20c>;			// blocks bypassed at probe (1 << D9ISP_BLK_*)
 *		ports { port@0 { reg = <0>; data-lanes = <1 2 3 4>; ep: endpoint { remote-endpoint = <&cam>; }; }; };
 *	};
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/slab.h>
#include <linux/dma-mapping.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-mc.h>

#include "d9isp.h"

#define D9ISP_MIN_SIZE		64
#define D9ISP_MAX_HEIGHT	4320
#define D9ISP_MAX_OUT_WIDTH	8192

static const u32 d9isp_sink_codes[] = {
	MEDIA_BUS_FMT_SRGGB10_1X10, MEDIA_BUS_FMT_SGRBG10_1X10, MEDIA_BUS_FMT_SGBRG10_1X10, MEDIA_BUS_FMT_SBGGR10_1X10,
};

static const u32 d9isp_src_codes[] = {
	MEDIA_BUS_FMT_RBG888_1X24, MEDIA_BUS_FMT_RBG101010_1X30, MEDIA_BUS_FMT_VUY8_1X24, MEDIA_BUS_FMT_VUY10_1X30,
	/* the last D9ISP_SUB_CODES: YUV 4:2:2 / 4:2:0, only with CFG_SUB_OUT (2026-12-19) */
	MEDIA_BUS_FMT_UYVY8_1X16, MEDIA_BUS_FMT_UYVY10_1X20, MEDIA_BUS_FMT_VYYUYY8_1X24, MEDIA_BUS_FMT_VYYUYY10_4X20,
};
#define D9ISP_SUB_CODES		4

static unsigned int d9isp_n_src_codes(struct d9isp *isp)
{
	return ARRAY_SIZE(d9isp_src_codes) - ((isp->config & CFG_SUB_OUT) ? 0 : D9ISP_SUB_CODES);
}

static bool d9isp_code_sub(u32 code)
{
	return code == MEDIA_BUS_FMT_UYVY8_1X16 || code == MEDIA_BUS_FMT_UYVY10_1X20 ||
	       code == MEDIA_BUS_FMT_VYYUYY8_1X24 || code == MEDIA_BUS_FMT_VYYUYY10_4X20;
}

static inline struct d9isp *sd_to_isp(struct v4l2_subdev *sd)
{
	return container_of(sd, struct d9isp, sd);
}

/* ---- formats ---- */

static void d9isp_default_fmt(struct v4l2_mbus_framefmt *f, unsigned int pad)
{
	memset(f, 0, sizeof(*f));
	f->width = 1920;
	f->height = 1080;
	f->code = pad ? MEDIA_BUS_FMT_RBG888_1X24 : MEDIA_BUS_FMT_SRGGB10_1X10;
	f->field = V4L2_FIELD_NONE;
	f->colorspace = pad ? V4L2_COLORSPACE_SRGB : V4L2_COLORSPACE_RAW;
}

static bool d9isp_code_in(u32 code, const u32 *codes, unsigned int n)
{
	while (n--)
		if (codes[n] == code)
			return true;
	return false;
}

static struct v4l2_mbus_framefmt *d9isp_fmt(struct d9isp *isp, struct v4l2_subdev_state *state, unsigned int pad,
					    u32 which)
{
	if (which == V4L2_SUBDEV_FORMAT_TRY)
		return v4l2_subdev_state_get_format(state, pad);
	return &isp->fmt[pad];
}

static int d9isp_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *state)
{
	d9isp_default_fmt(v4l2_subdev_state_get_format(state, 0), 0);
	d9isp_default_fmt(v4l2_subdev_state_get_format(state, 1), 1);
	return 0;
}

static int d9isp_enum_mbus_code(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->pad == 0) {
		if (code->index >= ARRAY_SIZE(d9isp_sink_codes))
			return -EINVAL;
		code->code = d9isp_sink_codes[code->index];
	} else {
		if (code->index >= d9isp_n_src_codes(sd_to_isp(sd)))
			return -EINVAL;
		code->code = d9isp_src_codes[code->index];
	}
	return 0;
}

static int d9isp_enum_frame_size(struct v4l2_subdev *sd, struct v4l2_subdev_state *state,
				 struct v4l2_subdev_frame_size_enum *fse)
{
	struct d9isp *isp = sd_to_isp(sd);

	if (fse->index)
		return -EINVAL;
	if (fse->pad == 0 ? !d9isp_code_in(fse->code, d9isp_sink_codes, ARRAY_SIZE(d9isp_sink_codes)) :
			    !d9isp_code_in(fse->code, d9isp_src_codes, d9isp_n_src_codes(isp)))
		return -EINVAL;
	fse->min_width = D9ISP_MIN_SIZE;
	fse->min_height = D9ISP_MIN_SIZE;
	fse->max_width = fse->pad == 0 ? isp->max_cols : D9ISP_MAX_OUT_WIDTH;
	fse->max_height = D9ISP_MAX_HEIGHT;
	return 0;
}

static int d9isp_get_fmt(struct v4l2_subdev *sd, struct v4l2_subdev_state *state, struct v4l2_subdev_format *fmt)
{
	struct d9isp *isp = sd_to_isp(sd);

	if (fmt->pad > 1)
		return -EINVAL;
	mutex_lock(&isp->lock);
	fmt->format = *d9isp_fmt(isp, state, fmt->pad, fmt->which);
	mutex_unlock(&isp->lock);
	return 0;
}

/*
 * Sink: the sensor's raw format (the code gives the CFA phase), line length up to the bitstream's MAX_COLS and a
 * multiple of the pixels per clock. Source: any size the scaler makes (up / down, H and V independent), RGB or,
 * through the scaler's colour conversion, YUV 4:4:4.
 */
static int d9isp_set_fmt(struct v4l2_subdev *sd, struct v4l2_subdev_state *state, struct v4l2_subdev_format *fmt)
{
	struct d9isp *isp = sd_to_isp(sd);
	struct v4l2_mbus_framefmt *f;
	u32 maxw;

	if (fmt->pad > 1)
		return -EINVAL;
	mutex_lock(&isp->lock);
	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE && isp->streaming) {
		mutex_unlock(&isp->lock);
		return -EBUSY;
	}
	f = d9isp_fmt(isp, state, fmt->pad, fmt->which);
	if (fmt->pad == 0) {
		if (!d9isp_code_in(fmt->format.code, d9isp_sink_codes, ARRAY_SIZE(d9isp_sink_codes)))
			fmt->format.code = MEDIA_BUS_FMT_SRGGB10_1X10;
		maxw = isp->max_cols;
		fmt->format.colorspace = V4L2_COLORSPACE_RAW;
	} else {
		if (!d9isp_code_in(fmt->format.code, d9isp_src_codes, d9isp_n_src_codes(isp)))
			fmt->format.code = MEDIA_BUS_FMT_RBG888_1X24;
		maxw = D9ISP_MAX_OUT_WIDTH;
		fmt->format.colorspace = V4L2_COLORSPACE_SRGB;
	}
	fmt->format.width = clamp_t(u32, fmt->format.width, D9ISP_MIN_SIZE, maxw);
	/* both pads: whole beats (the capture node aligns its width the same way, D7) */
	fmt->format.width = ALIGN_DOWN(fmt->format.width, isp->ppc);
	fmt->format.height = clamp_t(u32, fmt->format.height, D9ISP_MIN_SIZE, D9ISP_MAX_HEIGHT);
	if (fmt->pad == 1 && d9isp_code_sub(fmt->format.code)) {	/* pixel pairs, line pairs (4:2:0) */
		fmt->format.width = ALIGN_DOWN(fmt->format.width, 2);
		fmt->format.height = ALIGN_DOWN(fmt->format.height, 2);
	}
	fmt->format.field = V4L2_FIELD_NONE;
	fmt->format.ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->format.quantization = V4L2_QUANTIZATION_DEFAULT;
	fmt->format.xfer_func = V4L2_XFER_FUNC_DEFAULT;
	*f = fmt->format;
	mutex_unlock(&isp->lock);
	return 0;
}

static int d9isp_log_status(struct v4l2_subdev *sd)
{
	struct d9isp *isp = sd_to_isp(sd);
	struct d9isp_status *st = kzalloc(sizeof(*st), GFP_KERNEL);

	if (!st)
		return -ENOMEM;
	mutex_lock(&isp->lock);
	d9isp_csi2_log_status(isp);
	d9isp_status(isp, st);
	mutex_unlock(&isp->lock);
	dev_info(isp->dev, "bypass requested %03x, in effect %03x; frames %u, dropped %u, scaler dropped %u\n",
		 st->bypass_req, st->bypass_active, st->frames, st->frames_dropped, st->scaler_dropped);
	dev_info(isp->dev, "writer: status %02x, errors %u, overflow cuts %u, longest stall %u (limit %u)\n",
		 st->fb_status, st->fb_errors, st->fb_overflows, st->fb_stall >> 16, st->fb_stall & 0xffff);
	dev_info(isp->dev, "ae: mean %u/16, lines %u, again %u/1024, dgain %u/1024, converged %u; awb gains %u %u %u\n",
		 st->ae_mean, st->ae_lines, st->ae_again, st->ae_dgain, st->ae_converged, st->awb_gain[0],
		 st->awb_gain[1], st->awb_gain[2]);
	kfree(st);
	return v4l2_ctrl_subdev_log_status(sd);
}

static long d9isp_sd_ioctl(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	return d9isp_ioctl(sd_to_isp(sd), cmd, arg);
}

static const struct v4l2_subdev_core_ops d9isp_core_ops = {
	.log_status = d9isp_log_status,
	.ioctl = d9isp_sd_ioctl,
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_pad_ops d9isp_pad_ops = {
	.enum_mbus_code = d9isp_enum_mbus_code,
	.enum_frame_size = d9isp_enum_frame_size,
	.get_fmt = d9isp_get_fmt,
	.set_fmt = d9isp_set_fmt,
	.link_validate = v4l2_subdev_link_validate_default,
};

static const struct v4l2_subdev_ops d9isp_sd_ops = {
	.core = &d9isp_core_ops,
	.pad = &d9isp_pad_ops,
};

static const struct v4l2_subdev_internal_ops d9isp_internal_ops = {
	.init_state = d9isp_init_state,
};

static const struct media_entity_operations d9isp_entity_ops = {
	.link_validate = v4l2_subdev_link_validate,
};

/* ---- streaming: the ISP, then the sensor (the writer is armed before, by the video node) ---- */

int d9isp_stream(struct d9isp *isp, bool on)
{
	struct v4l2_subdev *sensor;
	int ret;

	mutex_lock(&isp->lock);
	sensor = isp->sensor;
	if (on) {
		if (!sensor) {
			ret = -ENODEV;
			goto out;
		}
		/* under the lock that set_fmt takes: the source format cannot change between the check and the start */
		ret = d9isp_check_format(isp);
		if (ret)
			goto out;
		ret = d9isp_pipe_start(isp);
		if (ret)
			goto out;
		isp->streaming = true;
		d9isp_af_start(isp);
		ret = v4l2_subdev_call(sensor, core, s_power, 1);
		if (ret && ret != -ENOIOCTLCMD)
			goto err_pipe;
		ret = v4l2_subdev_call(sensor, video, s_stream, 1);
		if (ret) {
			v4l2_subdev_call(sensor, core, s_power, 0);
			goto err_pipe;
		}
	} else {
		if (sensor) {
			v4l2_subdev_call(sensor, video, s_stream, 0);
			v4l2_subdev_call(sensor, core, s_power, 0);
		}
		if (isp->streaming) {
			d9isp_af_stop(isp);
			d9isp_pipe_stop(isp);
		}
		isp->streaming = false;
	}
	ret = 0;
	goto out;

err_pipe:
	d9isp_af_stop(isp);
	d9isp_pipe_stop(isp);
	isp->streaming = false;
out:
	mutex_unlock(&isp->lock);
	return ret;
}

/* ---- the sensor ---- */

static int d9isp_notify_bound(struct v4l2_async_notifier *nf, struct v4l2_subdev *sd,
			      struct v4l2_async_connection *asc)
{
	struct d9isp *isp = container_of(nf, struct d9isp, notifier);
	int ret;

	ret = v4l2_create_fwnode_links_to_pad(sd, &isp->pads[0], MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE);
	if (ret) {
		dev_err(isp->dev, "no link from %s: %d\n", sd->name, ret);
		return ret;
	}
	mutex_lock(&isp->lock);
	isp->sensor = sd;
	d9isp_ae_bind(isp, sd);
	mutex_unlock(&isp->lock);
	dev_info(isp->dev, "sensor %s bound\n", sd->name);
	return 0;
}

static void d9isp_notify_unbind(struct v4l2_async_notifier *nf, struct v4l2_subdev *sd,
				struct v4l2_async_connection *asc)
{
	struct d9isp *isp = container_of(nf, struct d9isp, notifier);

	mutex_lock(&isp->lock);
	d9isp_af_unbind(isp);
	d9isp_ae_unbind(isp);
	isp->sensor = NULL;
	mutex_unlock(&isp->lock);
}

/*
 * Again after every rebind of the sensor driver: only the subdev nodes (the ones that exist already are skipped); the
 * media device is registered once, in probe (D5)
 */
static int d9isp_notify_complete(struct v4l2_async_notifier *nf)
{
	struct d9isp *isp = container_of(nf, struct d9isp, notifier);

	/* the sensor's own subdevs are here too now: the lens */
	mutex_lock(&isp->lock);
	d9isp_af_bind(isp);
	d9isp_ae_apply_bits(isp);
	mutex_unlock(&isp->lock);
	return v4l2_device_register_subdev_nodes(&isp->v4l2_dev);
}

static const struct v4l2_async_notifier_operations d9isp_notify_ops = {
	.bound = d9isp_notify_bound,
	.unbind = d9isp_notify_unbind,
	.complete = d9isp_notify_complete,
};

static int d9isp_parse_sensor(struct d9isp *isp)
{
	struct fwnode_handle *ep;
	struct v4l2_async_connection *asc;

	ep = fwnode_graph_get_endpoint_by_id(dev_fwnode(isp->dev), 0, 0, FWNODE_GRAPH_ENDPOINT_NEXT);
	if (!ep)
		return dev_err_probe(isp->dev, -EINVAL, "no endpoint on port 0 (sensor)\n");
	asc = v4l2_async_nf_add_fwnode_remote(&isp->notifier, ep, struct v4l2_async_connection);
	fwnode_handle_put(ep);
	return PTR_ERR_OR_ZERO(asc);
}

/* ---- sysfs: the d9isp-ae driver's status line (scripts parse it), and a summary ---- */

/* under the lock: the sensor's I2C client goes away with an unbind (D9) */
static ssize_t ae_status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct d9isp *isp = dev_get_drvdata(dev);
	struct d9isp_ae *ae = &isp->ae;
	u32 st = isp_rd(isp, D9ISP_AE + AE_REQ_STAT);
	ssize_t n;

	mutex_lock(&isp->lock);
	n = sysfs_emit(buf, "sensor %s %s, lines %u, gain code %u, requests %u, answered %u, lapsed %u, syncs %u, "
		       "errors %u (last %d)\n", ae->sens ? ae->sens->name : "none",
		       ae->client ? dev_name(&ae->client->dev) : "-", ae->lines, ae->code, st & 0xffff,
		       ae->answers, (st >> 16) & 0xff, ae->syncs, ae->errors, ae->last_err);
	mutex_unlock(&isp->lock);
	return n;
}
static DEVICE_ATTR_RO(ae_status);

static ssize_t af_status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct d9isp *isp = dev_get_drvdata(dev);
	ssize_t n;

	mutex_lock(&isp->lock);
	n = d9isp_af_show(isp, buf);
	mutex_unlock(&isp->lock);
	return n;
}
static DEVICE_ATTR_RO(af_status);

static ssize_t csi2_isr_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct d9isp *isp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "0x%08x\n", isp->csi_isr_seen);
}

/* any write clears the bits seen */
static ssize_t csi2_isr_store(struct device *dev, struct device_attribute *attr, const char *buf, size_t n)
{
	struct d9isp *isp = dev_get_drvdata(dev);

	isp->csi_isr_seen = 0;
	return n;
}
static DEVICE_ATTR_RW(csi2_isr);

static ssize_t status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct d9isp *isp = dev_get_drvdata(dev);
	struct d9isp_status *st = kzalloc(sizeof(*st), GFP_KERNEL);
	u32 lsc_grid = 0, reg_to;
	ssize_t n;

	if (!st)
		return -ENOMEM;
	mutex_lock(&isp->lock);
	d9isp_status(isp, st);
	/* LSC: a frame larger than the grid (R6); register port: blocks that did not answer (R22, 0 before) */
	if (isp_has(isp, D9ISP_BLK_LSC))
		lsc_grid = !!(isp_rd(isp, D9ISP_LSC + LSC_STATUS) & LSC_ST_GRID);
	reg_to = isp_rd(isp, D9ISP_INFO + INFO_REG_TIMEOUT);
	mutex_unlock(&isp->lock);
	n = sysfs_emit(buf,
		       "streaming %u, frames %u, dropped %u, scaler dropped %u\n"
		       "bypass requested 0x%03x, in effect 0x%03x\n"
		       /* 2026-12-20: CSR bit 1 spelled out (sticky; the writer or the pipeline held the stream too long) */
		       "csi2 frames %u, errors %u, lines dropped %u, isr seen 0x%08x, csr 0x%08x (line buffer full %u)\n"
		       /*
			* 2026-12-20: the last VC0 packet's data type and size. The receiver passes RAW10 (0x2b) only: the
			* AR1335 PN9 test pattern (0x0600 = 4) comes as 0x33, so no frame reaches the ISP while it is on.
			*/
		       "csi2 vc0 data type 0x%02x, %u lines, %u bytes per line\n"
		       "dpc hot %u cold %u frames %u late %u\n"
		       "bnr changed %u, sharp changed %u\n"
		       "awb gains %u %u %u, means %u %u %u (/256), frames %u\n"
		       "ae mean %u (/16), lines %u, again %u, dgain %u (/1024), converged %u, requests %u, lapsed %u\n"
		       "ccm %d %d %d %d %d %d %d %d %d, offsets %d %d %d\n"
		       "lsc grid exceeded %u, register timeouts 0x%02x\n"
		       /* 2026-12-20: writer status (P5), AE mean after the digital gain (R1) */
		       "writer status 0x%02x, errors %u, overflow cuts %u, last frame 0x%02x %u lines, "
		       "stall limit %u, longest %u\n"
		       "ae mean out %u (/16)\n",
		       st->streaming, st->frames, st->frames_dropped, st->scaler_dropped,
		       st->bypass_req, st->bypass_active,
		       st->csi2_frames, st->csi2_errors, st->csi2_lines_dropped, st->csi2_isr_seen, st->csi2_csr,
		       !!(st->csi2_csr & BIT(1)),
		       st->csi2_vc0_dt, st->csi2_vc0_info >> 16, st->csi2_vc0_info & 0xffff,
		       st->dpc_hot, st->dpc_cold, st->dpc_frames, st->dpc_late,
		       st->bnr_changed, st->sharp_changed,
		       st->awb_gain[0], st->awb_gain[1], st->awb_gain[2], st->awb_mean[0], st->awb_mean[1],
		       st->awb_mean[2], st->awb_frames,
		       st->ae_mean, st->ae_lines, st->ae_again, st->ae_dgain, st->ae_converged, st->ae_requests,
		       st->ae_lapsed,
		       st->ccm_matrix[0], st->ccm_matrix[1], st->ccm_matrix[2], st->ccm_matrix[3], st->ccm_matrix[4],
		       st->ccm_matrix[5], st->ccm_matrix[6], st->ccm_matrix[7], st->ccm_matrix[8],
		       st->ccm_offset[0], st->ccm_offset[1], st->ccm_offset[2],
		       lsc_grid, reg_to,
		       st->fb_status, st->fb_errors, st->fb_overflows, st->fb_last & 0x3f, st->fb_last >> 16,
		       st->fb_stall & 0xffff, st->fb_stall >> 16,
		       st->ae_mean_out);
	kfree(st);
	return n;
}
static DEVICE_ATTR_RO(status);

static struct attribute *d9isp_attrs[] = {
	&dev_attr_ae_status.attr,
	&dev_attr_af_status.attr,
	&dev_attr_csi2_isr.attr,
	&dev_attr_status.attr,
	NULL
};
ATTRIBUTE_GROUPS(d9isp);

/* ---- probe ---- */

static u32 d9isp_check_id(struct d9isp *isp, unsigned int blk, u32 base, u32 id, const char *name)
{
	u32 v;

	if (!isp_has(isp, blk))
		return 0;
	v = isp_rd(isp, base + D9ISP_ID_REG);
	if (v == id)
		return BIT(blk);
	dev_warn(isp->dev, "%s: ID %08x, expected %08x: left alone\n", name, v, id);
	return 0;
}

static int d9isp_hw_init(struct d9isp *isp)
{
	u32 id = isp_rd(isp, D9ISP_INFO + INFO_ID), present;

	if (id != INFO_ID_D9IS)
		return dev_err_probe(isp->dev, -ENODEV, "ID %08x, not a d9isp_top (%08x)\n", id, INFO_ID_D9IS);
	isp->version = isp_rd(isp, D9ISP_INFO + INFO_VERSION);
	isp->config = isp_rd(isp, D9ISP_INFO + INFO_CONFIG);
	isp->max_cols = isp_rd(isp, D9ISP_INFO + INFO_MAX_COLS);
	isp->ppc = FIELD_GET(CFG_PPC, isp->config) ?: 1;
	isp->obpc = FIELD_GET(CFG_OBPC, isp->config);
	isp->lanes = FIELD_GET(CFG_LANES, isp->config);
	if (!isp->max_cols)
		isp->max_cols = 5120;

	/* always there: AWB, AE, demosaic, CCM, gamma, scaler; the others per configuration bit */
	isp->present = BIT(D9ISP_BLK_AWB) | BIT(D9ISP_BLK_AE) | BIT(D9ISP_BLK_DEMOSAIC) | BIT(D9ISP_BLK_CCM) |
		       BIT(D9ISP_BLK_GAMMA) | BIT(D9ISP_BLK_SCALER);
	if (isp->config & CFG_CSI2RX)
		isp->present |= BIT(D9ISP_BLK_CSI2RX);
	if (isp->config & CFG_DPC)
		isp->present |= BIT(D9ISP_BLK_DPC);
	if (isp->config & CFG_LSC)
		isp->present |= BIT(D9ISP_BLK_LSC);
	if (isp->config & CFG_BNR)
		isp->present |= BIT(D9ISP_BLK_BNR);
	if (isp->config & CFG_SHARP)
		isp->present |= BIT(D9ISP_BLK_SHARP);
	if (isp->config & CFG_FRMBUF)
		isp->present |= BIT(D9ISP_BLK_FRMBUF);
	if (isp->config & CFG_AF)
		isp->present |= BIT(D9ISP_BLK_AF);

	/* blocks with an ID register must answer with it */
	present = isp->present & ~(BIT(D9ISP_BLK_DPC) | BIT(D9ISP_BLK_LSC) | BIT(D9ISP_BLK_BNR) | BIT(D9ISP_BLK_SHARP) |
				   BIT(D9ISP_BLK_CCM) | BIT(D9ISP_BLK_AWB) | BIT(D9ISP_BLK_AE) | BIT(D9ISP_BLK_AF));
	present |= d9isp_check_id(isp, D9ISP_BLK_DPC, D9ISP_DPC, ID_DPC, "DPC");
	present |= d9isp_check_id(isp, D9ISP_BLK_LSC, D9ISP_LSC, ID_LSC, "LSC");
	present |= d9isp_check_id(isp, D9ISP_BLK_BNR, D9ISP_BNR, ID_BNR, "BNR");
	present |= d9isp_check_id(isp, D9ISP_BLK_SHARP, D9ISP_SHARP, ID_SHARP, "sharpening");
	present |= d9isp_check_id(isp, D9ISP_BLK_CCM, D9ISP_CCM, ID_CCM, "CCM");
	present |= d9isp_check_id(isp, D9ISP_BLK_AWB, D9ISP_AWB, ID_AWB, "AWB");
	present |= d9isp_check_id(isp, D9ISP_BLK_AE, D9ISP_AE, ID_AE, "AE");
	present |= d9isp_check_id(isp, D9ISP_BLK_AF, D9ISP_AF, ID_AF, "AF");
	isp->present = present;
	if (!isp_has(isp, D9ISP_BLK_FRMBUF) || !isp_has(isp, D9ISP_BLK_AE) || !isp_has(isp, D9ISP_BLK_AWB) ||
	    !isp_has(isp, D9ISP_BLK_CCM))
		return dev_err_probe(isp->dev, -ENODEV, "configuration %08x: writer, AE, AWB or CCM missing\n",
				     isp->config);

	dev_info(isp->dev, "d9isp_top %u.%u, configuration %08x: %u ppc, %u bit out, %u lanes, %u columns, blocks %03x\n",
		 isp->version >> 16, isp->version & 0xffff, isp->config, isp->ppc, isp->obpc, isp->lanes,
		 isp->max_cols, isp->present);
	return 0;
}

static int d9isp_get_resets(struct d9isp *isp)
{
	struct { struct gpio_desc **g; const char *name; } r[] = {
		{ &isp->rst_dmsc, "demosaic-reset" }, { &isp->rst_gamma, "gamma-reset" },
		{ &isp->rst_scl, "scaler-reset" }, { &isp->rst_fb, "fb-reset" },
	};
	unsigned int i;

	/* requested in reset, then released: the cores start from their reset state */
	for (i = 0; i < ARRAY_SIZE(r); i++) {
		*r[i].g = devm_gpiod_get_optional(isp->dev, r[i].name, GPIOD_OUT_HIGH);
		if (IS_ERR(*r[i].g))
			return dev_err_probe(isp->dev, PTR_ERR(*r[i].g), "%s gpio\n", r[i].name);
	}
	udelay(2);
	for (i = 0; i < ARRAY_SIZE(r); i++)
		if (*r[i].g)
			gpiod_set_value_cansleep(*r[i].g, 0);
	udelay(2);
	return 0;
}

/*
 * struct d9isp lives until the last open file of the video and subdev nodes is closed (they hold references on the
 * V4L2 device), which can be after the driver is unbound: nothing of it is device-managed memory, and nothing that
 * device-managed cleanup runs after remove() may use it (the interrupts and clocks are released by hand).
 */
static void d9isp_release(struct v4l2_device *v4l2_dev)
{
	struct d9isp *isp = container_of(v4l2_dev, struct d9isp, v4l2_dev);

	v4l2_ctrl_handler_free(&isp->ctrls);
	mutex_destroy(&isp->lock);
	mutex_destroy(&isp->vlock);
	kfree(isp->lsc);
	kfree(isp);
}

#define D9ISP_IRQ_CSI	BIT(0)
#define D9ISP_IRQ_FB	BIT(1)
#define D9ISP_IRQ_AE	BIT(2)

static void d9isp_free_irqs(struct d9isp *isp)
{
	if (isp->irqs & D9ISP_IRQ_AE)
		free_irq(isp->irq_ae, isp);
	if (isp->irqs & D9ISP_IRQ_FB)
		free_irq(isp->irq_fb, isp);
	if (isp->irqs & D9ISP_IRQ_CSI)
		free_irq(isp->irq_csi, isp);
	isp->irqs = 0;
}

static void d9isp_flat_lsc(struct d9isp *isp)
{
	unsigned int p, i, j;

	if (isp_has(isp, D9ISP_BLK_LSC)) {	/* an absent block's window answers with a bus error */
		isp->lsc->cell_x = isp_rd(isp, D9ISP_LSC + LSC_CELL) & 0xf;
		isp->lsc->cell_y = (isp_rd(isp, D9ISP_LSC + LSC_CELL) >> 8) & 0xf;
		isp->lsc->black = isp_rd(isp, D9ISP_LSC + LSC_BLACK) & 0x3ff;
	}
	for (p = 0; p < 4; p++)
		for (i = 0; i < 32; i++)
			for (j = 0; j < 32; j++)
				isp->lsc->gain[p][i][j] = 4096;
	/* the hardware too: after a module reload it still holds the last table, G_LSC would not report it (D10) */
	if (isp_has(isp, D9ISP_BLK_LSC))
		d9isp_lsc_write(isp, isp->lsc);
}

static int d9isp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct d9isp *isp;
	struct resource *res;
	int ret;

	/* not devm: see d9isp_release() */
	isp = kzalloc(sizeof(*isp), GFP_KERNEL);
	if (!isp)
		return -ENOMEM;
	isp->lsc = kzalloc(sizeof(*isp->lsc), GFP_KERNEL);
	if (!isp->lsc) {
		kfree(isp);
		return -ENOMEM;
	}
	isp->dev = dev;
	mutex_init(&isp->lock);
	mutex_init(&isp->vlock);
	spin_lock_init(&isp->reg_lock);
	spin_lock_init(&isp->qlock);
	INIT_LIST_HEAD(&isp->queued);
	platform_set_drvdata(pdev, isp);

	isp->base = devm_platform_get_and_ioremap_resource(pdev, 0, &res);
	if (IS_ERR(isp->base)) {
		ret = PTR_ERR(isp->base);
		goto err_free;
	}
	isp->phys = res->start;
	if (resource_size(res) < D9ISP_WINDOW) {
		ret = dev_err_probe(dev, -EINVAL, "register window %pR smaller than 1 MB\n", res);
		goto err_free;
	}

	ret = devm_clk_bulk_get_all(dev, &isp->clks);
	if (ret < 0) {
		ret = dev_err_probe(dev, ret, "clocks\n");
		goto err_free;
	}
	isp->nclks = ret;
	ret = clk_bulk_prepare_enable(isp->nclks, isp->clks);
	if (ret) {
		ret = dev_err_probe(dev, ret, "clock enable\n");
		goto err_free;
	}

	ret = d9isp_get_resets(isp);
	if (ret)
		goto err_clk;
	ret = d9isp_hw_init(isp);
	if (ret)
		goto err_clk;
	isp->csi_dt = 0x2b;
	of_property_read_u32(dev->of_node, "xlnx,csi-pxl-format", &isp->csi_dt);

	isp->irq_csi = platform_get_irq_byname_optional(pdev, "csi2rx");
	isp->irq_fb = platform_get_irq_byname(pdev, "frmbuf");
	if (isp->irq_fb < 0) {
		ret = isp->irq_fb;
		goto err_clk;
	}
	isp->irq_ae = platform_get_irq_byname(pdev, "ae");
	if (isp->irq_ae < 0) {
		ret = isp->irq_ae;
		goto err_clk;
	}

	d9isp_flat_lsc(isp);

	ret = of_reserved_mem_device_init(dev);
	if (ret && ret != -ENODEV)
		dev_warn(dev, "memory-region: %d, buffers from the default CMA\n", ret);
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(64));
	if (ret)
		goto err_mem;

	/* hardware to a known state; the controls then write every setting */
	d9isp_csi2_init(isp);
	d9isp_scaler_init(isp);
	isp_wr(isp, D9ISP_AE + AE_CTRL, isp_rd(isp, D9ISP_AE + AE_CTRL) &
	       ~(AE_CTRL_SENSOR | AE_CTRL_REQ_IRQ | AE_CTRL_IRQ));

	/* subdev */
	v4l2_subdev_init(&isp->sd, &d9isp_sd_ops);
	isp->sd.internal_ops = &d9isp_internal_ops;
	isp->sd.owner = THIS_MODULE;
	isp->sd.dev = dev;
	isp->sd.fwnode = dev_fwnode(dev);
	isp->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	isp->sd.entity.function = MEDIA_ENT_F_PROC_VIDEO_ISP;
	isp->sd.entity.ops = &d9isp_entity_ops;
	strscpy(isp->sd.name, dev_name(dev), sizeof(isp->sd.name));
	v4l2_set_subdevdata(&isp->sd, isp);
	isp->pads[0].flags = MEDIA_PAD_FL_SINK | MEDIA_PAD_FL_MUST_CONNECT;
	isp->pads[1].flags = MEDIA_PAD_FL_SOURCE;
	d9isp_default_fmt(&isp->fmt[0], 0);
	d9isp_default_fmt(&isp->fmt[1], 1);
	ret = media_entity_pads_init(&isp->sd.entity, 2, isp->pads);
	if (ret)
		goto err_mem;

	ret = d9isp_ctrls_init(isp);
	if (ret)
		goto err_entity;
	ret = v4l2_ctrl_handler_setup(&isp->ctrls);
	if (ret)
		goto err_ctrls;

	/* media device, V4L2 device */
	isp->mdev.dev = dev;
	strscpy(isp->mdev.model, "d9ISP", sizeof(isp->mdev.model));
	snprintf(isp->mdev.bus_info, sizeof(isp->mdev.bus_info), "platform:%s", dev_name(dev));
	media_device_init(&isp->mdev);
	isp->v4l2_dev.mdev = &isp->mdev;
	ret = v4l2_device_register(dev, &isp->v4l2_dev);
	if (ret)
		goto err_mdev;
	/* from here on isp is freed by the last v4l2_device_put() */
	isp->v4l2_dev.release = d9isp_release;
	ret = v4l2_device_register_subdev(&isp->v4l2_dev, &isp->sd);
	if (ret)
		goto err_v4l2;
	ret = d9isp_video_init(isp);
	if (ret)
		goto err_v4l2;

	/* interrupts (not devm: they are freed before isp, see d9isp_release()) */
	if (isp->irq_csi > 0 && isp_has(isp, D9ISP_BLK_CSI2RX)) {
		ret = request_irq(isp->irq_csi, d9isp_csi2_irq, 0, "d9isp-csi2", isp);
		if (ret)
			goto err_video;
		isp->irqs |= D9ISP_IRQ_CSI;
	}
	ret = request_irq(isp->irq_fb, d9isp_fb_irq, 0, "d9isp-fb", isp);
	if (ret)
		goto err_video;
	isp->irqs |= D9ISP_IRQ_FB;
	ret = request_threaded_irq(isp->irq_ae, NULL, d9isp_ae_irq, IRQF_ONESHOT, "d9isp-ae", isp);
	if (ret)
		goto err_video;
	isp->irqs |= D9ISP_IRQ_AE;

	/* the media device once, here: the sensor's entity and links join it when it binds (D5) */
	ret = media_device_register(&isp->mdev);
	if (ret)
		goto err_video;

	/* the sensor */
	v4l2_async_nf_init(&isp->notifier, &isp->v4l2_dev);
	isp->notifier.ops = &d9isp_notify_ops;
	ret = d9isp_parse_sensor(isp);
	if (ret)
		goto err_nf;
	ret = v4l2_async_nf_register(&isp->notifier);
	if (ret)
		goto err_nf;
	return 0;

err_nf:
	v4l2_async_nf_cleanup(&isp->notifier);
	media_device_unregister(&isp->mdev);
err_video:
	d9isp_free_irqs(isp);
	d9isp_video_cleanup(isp);
err_v4l2:
	/* registered V4L2 device: a node may be open already, so the last reference frees the controls and isp */
	v4l2_device_unregister(&isp->v4l2_dev);		/* the subdev too */
	media_device_cleanup(&isp->mdev);
	media_entity_cleanup(&isp->sd.entity);
	of_reserved_mem_device_release(dev);
	clk_bulk_disable_unprepare(isp->nclks, isp->clks);
	v4l2_device_put(&isp->v4l2_dev);
	return ret;

err_mdev:
	media_device_cleanup(&isp->mdev);
err_ctrls:
	v4l2_ctrl_handler_free(&isp->ctrls);
err_entity:
	media_entity_cleanup(&isp->sd.entity);
err_mem:
	of_reserved_mem_device_release(dev);
err_clk:
	clk_bulk_disable_unprepare(isp->nclks, isp->clks);
err_free:
	kfree(isp->lsc);
	kfree(isp);
	return ret;
}

static void d9isp_remove(struct platform_device *pdev)
{
	struct d9isp *isp = platform_get_drvdata(pdev);

	/*
	 * The capture node first, with the sensor still bound and the interrupts on: this stops a running stream
	 * (sensor, pipeline, frame writer: no more DMA) and fails the ioctls of files that stay open.
	 */
	d9isp_video_cleanup(isp);
	/* digital gain only from here on: no more sensor requests or interrupts */
	isp_wr(isp, D9ISP_AE + AE_CTRL, isp_rd(isp, D9ISP_AE + AE_CTRL) &
	       ~(AE_CTRL_SENSOR | AE_CTRL_REQ_IRQ | AE_CTRL_IRQ));
	d9isp_free_irqs(isp);
	v4l2_async_nf_unregister(&isp->notifier);
	v4l2_async_nf_cleanup(&isp->notifier);
	/* the matrix without saturation: a later probe takes the hardware's matrix as the controls' default (D10) */
	mutex_lock(&isp->lock);
	d9isp_ccm_park(isp);
	mutex_unlock(&isp->lock);
	media_device_unregister(&isp->mdev);
	v4l2_device_unregister_subdev(&isp->sd);
	v4l2_device_unregister(&isp->v4l2_dev);
	media_device_cleanup(&isp->mdev);
	media_entity_cleanup(&isp->sd.entity);
	of_reserved_mem_device_release(&pdev->dev);
	clk_bulk_disable_unprepare(isp->nclks, isp->clks);
	/* isp, its locks and the controls go with the last open file (d9isp_release()); the hardware is not used again */
	v4l2_device_put(&isp->v4l2_dev);
}

static const struct of_device_id d9isp_of_match[] = {
	{ .compatible = "d9isp,isp-1.0" },
	{ }
};
MODULE_DEVICE_TABLE(of, d9isp_of_match);

static struct platform_driver d9isp_driver = {
	.driver = {
		.name = D9ISP_NAME,
		.of_match_table = d9isp_of_match,
		.dev_groups = d9isp_groups,
	},
	.probe = d9isp_probe,
	.remove = d9isp_remove,
};
module_platform_driver(d9isp_driver);

MODULE_AUTHOR("Dmitriy Ivashin");
MODULE_DESCRIPTION("d9ISP camera pipeline (CSI-2 RX, ISP, scaler, frame buffer writer)");
MODULE_LICENSE("GPL");
