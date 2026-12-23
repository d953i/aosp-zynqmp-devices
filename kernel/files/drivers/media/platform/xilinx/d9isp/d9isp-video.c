// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: video capture node, the frame buffer writer
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * The writer (isp_frmbuf_wr, register compatible with AMD's v_frmbuf_wr) runs in auto-restart mode. "ready" says
 * it took the address registers for the frame that starts now, so the handler writes the address of the frame after
 * it; "done" says a frame is in memory. Without a queued buffer the next frame goes into the buffer being written
 * now, whose frame is then dropped (counted, not returned): the sensor never stalls and no spare frame of memory is
 * needed (at 16 MP that would be 49 MB of CMA per pipeline). Formats and the sequence follow AMD's xilinx_frmbuf.c and
 * xilinx-dma.c (Copyright (C) 2016 - 2025 Xilinx, Inc. / Advanced Micro Devices, Inc.); a buffer is returned at
 * the end of its frame instead of one frame later.
 */

#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-dma-contig.h>

#include "d9isp.h"

#define D9ISP_MIN_BUFS		4
#define D9ISP_STRIDE_ALIGN	16

/* writer VIDEO_FORMAT ids (xilinx_frmbuf.c) */
/*
 * The 4:2:x formats first (camera HALs take the first they support; 2026-12-19, bitstreams with CFG_SUB_OUT): the
 * scaler converts to YUV (BT.601 full range) and subsamples, the writer stores 8 bits per component.
 */
static const struct d9isp_format d9isp_formats[] = {
	/* fourcc               fb_id bpp cmo uv_vdiv ten_bit */
	{ V4L2_PIX_FMT_NV12,   19, 1, 3, 2, false },	/* Y_UV8_420 */
	{ V4L2_PIX_FMT_NV16,   18, 1, 2, 1, false },	/* Y_UV8 */
	{ V4L2_PIX_FMT_YUYV,   12, 2, 2, 0, false },	/* YUYV8 */
	{ V4L2_PIX_FMT_UYVY,   28, 2, 2, 0, false },	/* UYVY8 */
	{ V4L2_PIX_FMT_RGB24,  20, 3, 0, 0, false },	/* RGB8 */
	{ V4L2_PIX_FMT_BGR24,  29, 3, 0, 0, false },	/* BGR8 */
	{ V4L2_PIX_FMT_BGRX32, 10, 4, 0, 0, false },	/* RGBX8 */
	{ V4L2_PIX_FMT_XBGR32, 27, 4, 0, 0, false },	/* BGRX8 */
	{ V4L2_PIX_FMT_XBGR30, 15, 4, 0, 0, true },	/* RGBX10 */
	{ V4L2_PIX_FMT_VUY24,  21, 3, 1, 0, false },	/* YUV8 */
	{ V4L2_PIX_FMT_XVUY32, 11, 4, 1, 0, false },	/* YUVX8 */
};

#define D9ISP_DEFAULT_FOURCC	V4L2_PIX_FMT_RGB24

static bool d9isp_fmt_ok(struct d9isp *isp, const struct d9isp_format *f)
{
	if (f->cmo >= 2 && !(isp->config & CFG_SUB_OUT))
		return false;
	if (f->ten_bit)
		return (isp->config & CFG_RGBX10) && isp->obpc >= 10;
	return true;
}

static const struct d9isp_format *d9isp_find_format(struct d9isp *isp, u32 fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(d9isp_formats); i++)
		if (d9isp_formats[i].fourcc == fourcc && d9isp_fmt_ok(isp, &d9isp_formats[i]))
			return &d9isp_formats[i];
	return NULL;
}

/* the subdev source code a format needs */
static bool d9isp_code_fits(const struct d9isp_format *f, u32 code)
{
	if (f->cmo == 3)
		return code == MEDIA_BUS_FMT_VYYUYY8_1X24 || code == MEDIA_BUS_FMT_VYYUYY10_4X20;
	if (f->cmo == 2)
		return code == MEDIA_BUS_FMT_UYVY8_1X16 || code == MEDIA_BUS_FMT_UYVY10_1X20;
	if (f->cmo == 1)
		return code == MEDIA_BUS_FMT_VUY8_1X24 || code == MEDIA_BUS_FMT_VUY10_1X30;
	if (f->ten_bit)
		return code == MEDIA_BUS_FMT_RBG101010_1X30;
	return code == MEDIA_BUS_FMT_RBG888_1X24 || code == MEDIA_BUS_FMT_RBG101010_1X30;
}

static void d9isp_try_pix(struct d9isp *isp, struct v4l2_pix_format *pix, const struct d9isp_format **out)
{
	const struct d9isp_format *f = d9isp_find_format(isp, pix->pixelformat);
	u32 min_bpl;

	if (!f)
		f = d9isp_find_format(isp, D9ISP_DEFAULT_FOURCC);
	pix->pixelformat = f->fourcc;
	pix->width = clamp_t(u32, ALIGN_DOWN(pix->width, isp->ppc), 64, 8192);
	pix->height = clamp_t(u32, pix->height, 64, 4320);
	if (f->cmo >= 2) {
		/* the scaler pairs pixels (and lines, 4:2:0); PPC is 2 or 4, so only the height can be odd */
		pix->width = ALIGN_DOWN(pix->width, 2);
		pix->height = ALIGN_DOWN(pix->height, 2);
	}
	pix->field = V4L2_FIELD_NONE;
	min_bpl = ALIGN(pix->width * f->bpp, D9ISP_STRIDE_ALIGN);
	pix->bytesperline = clamp_t(u32, ALIGN(pix->bytesperline, D9ISP_STRIDE_ALIGN), min_bpl, 65520);
	pix->sizeimage = pix->bytesperline * pix->height;
	if (f->uv_vdiv)		/* the UV plane right after the Y plane, same stride */
		pix->sizeimage += pix->bytesperline * (pix->height / f->uv_vdiv);
	/*
	 * Off 2026-12-20 (YUV keeps SMPTE170M / REC709 when asked: GStreamer's v4l2src asks for its bt601 / bt709
	 * colorimetry that way and fails when the driver answers sRGB): pix->colorspace = V4L2_COLORSPACE_SRGB;
	 */
	if (!f->cmo || (pix->colorspace != V4L2_COLORSPACE_SMPTE170M && pix->colorspace != V4L2_COLORSPACE_REC709))
		pix->colorspace = V4L2_COLORSPACE_SRGB;
	/*
	 * YUV: the scaler's CSC_MATRIX, full range; BT.601 (JFIF, what Android's camera expects) unless BT.709 is asked
	 * for. Bitstreams before 2026-12-19 have no CSC_MATRIX: their U / V use AMD's analog scale (not standard).
	 * Limited range when asked for and the bitstream has it (CFG_CSC_LIM, 2026-12-20: Android shows and encodes the
	 * camera's preview / video NV12, dataspace unknown, as limited range; the camera HAL asks for it).
	 */
	if (f->cmo) {
		if (pix->ycbcr_enc != V4L2_YCBCR_ENC_709)
			pix->ycbcr_enc = V4L2_YCBCR_ENC_601;
		/* Off 2026-12-20 (limited range): pix->quantization = V4L2_QUANTIZATION_FULL_RANGE; */
		if (pix->quantization != V4L2_QUANTIZATION_LIM_RANGE || !(isp->config & CFG_CSC_LIM))
			pix->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	} else {
		pix->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
		pix->quantization = V4L2_QUANTIZATION_DEFAULT;
	}
	pix->xfer_func = V4L2_XFER_FUNC_DEFAULT;
	if (out)
		*out = f;
}

/* ---- writer ---- */

static void d9isp_fb_addr(struct d9isp *isp, struct d9isp_buffer *b)
{
	isp_wr(isp, D9ISP_FB + FB_ADDR_LO, lower_32_bits(b->addr));
	isp_wr(isp, D9ISP_FB + FB_ADDR_HI, upper_32_bits(b->addr));
	if (isp->vfmt->uv_vdiv) {
		/* NV12 / NV16: UV plane after the Y plane (bytesperline is a multiple of 16: so is this address) */
		dma_addr_t uv = b->addr + (dma_addr_t)isp->pix.bytesperline * isp->pix.height;

		isp_wr(isp, D9ISP_FB + FB_ADDR2_LO, lower_32_bits(uv));
		isp_wr(isp, D9ISP_FB + FB_ADDR2_HI, upper_32_bits(uv));
	}
}

static struct d9isp_buffer *d9isp_next_buf(struct d9isp *isp)
{
	struct d9isp_buffer *b = list_first_entry_or_null(&isp->queued, struct d9isp_buffer, list);

	if (b)
		list_del(&b->list);
	return b;
}

irqreturn_t d9isp_fb_irq(int irq, void *data)
{
	struct d9isp *isp = data;
	u32 st = isp_rd(isp, D9ISP_FB + FB_ISR);

	if (!st)
		return IRQ_NONE;
	isp_wr(isp, D9ISP_FB + FB_ISR, st);

	spin_lock(&isp->qlock);
	if (!isp->fb_running)
		goto out;

	if ((st & FB_INT_DONE) && isp->cur_busy) {
		struct d9isp_buffer *b = isp->hw_cur;

		isp->cur_busy = false;
		isp->hw_cur = NULL;
		if (b == isp->hw_next) {
			/* the next frame is already going into this buffer: drop this one */
			isp->dropped++;
		} else {
			/* P5 (2026-12-20): a frame cut by overflow, short or with a write error goes back as an error */
			u32 last = isp_rd(isp, D9ISP_FB + FB_LAST);
			bool bad = last & FB_LAST_BAD;

			b->vb.vb2_buf.timestamp = ktime_get_ns();
			b->vb.sequence = isp->sequence;
			b->vb.field = V4L2_FIELD_NONE;
			vb2_set_plane_payload(&b->vb.vb2_buf, 0, isp->pix.sizeimage);
			// Off 2026-12-20 (P5): vb2_buffer_done(&b->vb.vb2_buf, VB2_BUF_STATE_DONE);
			vb2_buffer_done(&b->vb.vb2_buf, bad ? VB2_BUF_STATE_ERROR : VB2_BUF_STATE_DONE);
			isp->frames++;
			if (bad)
				isp->fb_bad++;
			if (last & D9ISP_FB_ST_OVERFLOW)
				isp->fb_overflows++;
		}
		isp->sequence++;
	}

	if (st & FB_INT_READY) {
		/* the frame starting now goes to hw_next; give the writer the buffer for the one after */
		if (isp->cur_busy) {
			/* no "done" for the previous frame: count it, give its buffer back to the queue */
			if (isp->hw_cur != isp->hw_next)
				list_add(&isp->hw_cur->list, &isp->queued);
			isp->dropped++;
		}
		isp->hw_cur = isp->hw_next;
		isp->cur_busy = true;
		isp->hw_next = d9isp_next_buf(isp) ?: isp->hw_cur;
		d9isp_fb_addr(isp, isp->hw_next);
	}
out:
	spin_unlock(&isp->qlock);
	return IRQ_HANDLED;
}

/* ISR toggles on write (r_isr ^= data), as the AMD HLS cores: write back the bits that are set */
static void d9isp_fb_ack(struct d9isp *isp)
{
	u32 st = isp_rd(isp, D9ISP_FB + FB_ISR);

	if (st)
		isp_wr(isp, D9ISP_FB + FB_ISR, st);
}

static void d9isp_fb_start(struct d9isp *isp)
{
	unsigned long flags;

	isp_wr(isp, D9ISP_FB + FB_WIDTH, isp->pix.width);
	isp_wr(isp, D9ISP_FB + FB_HEIGHT, isp->pix.height);
	isp_wr(isp, D9ISP_FB + FB_STRIDE, isp->pix.bytesperline);
	isp_wr(isp, D9ISP_FB + FB_FORMAT, isp->vfmt->fb_id);

	spin_lock_irqsave(&isp->qlock, flags);
	isp->hw_cur = NULL;
	isp->cur_busy = false;
	isp->hw_next = d9isp_next_buf(isp);
	d9isp_fb_addr(isp, isp->hw_next);
	isp->sequence = 0;
	isp->frames = 0;
	isp->dropped = 0;
	isp->fb_bad = 0;
	isp->fb_overflows = 0;
	isp->fb_running = true;
	spin_unlock_irqrestore(&isp->qlock, flags);

	/* P5 status of this stream only: sticky flags, longest stall, counters (writers before P5 ignore these) */
	isp_wr(isp, D9ISP_FB + FB_STATUS, BIT(31) | 0x3f);
	isp_wr(isp, D9ISP_FB + FB_COUNT, 0);
	d9isp_fb_ack(isp);
	isp_wr(isp, D9ISP_FB + FB_IER, FB_INT_DONE | FB_INT_READY);
	isp_wr(isp, D9ISP_FB + FB_GIE, 1);
	/* whole values only: a read of CTRL clears done / ready */
	isp_wr(isp, D9ISP_FB + FB_CTRL, HLS_START | HLS_AUTO);
}

/*
 * Stop after the frame in progress. Without AUTO the writer goes idle at the end of a frame (the one it is writing,
 * or the next one when it waits for a frame start), so this needs the stream still running: call it before the
 * sensor and the pipeline stop. False: no frame end in time (no input); d9isp_fb_stop() then drops the frame.
 */
static bool d9isp_fb_quiesce(struct d9isp *isp)
{
	u32 v;

	isp_wr(isp, D9ISP_FB + FB_CTRL, 0);
	return !readl_poll_timeout(isp->base + D9ISP_FB + FB_CTRL, v, v & HLS_IDLE, 1000, 500000);
}

/* idle: d9isp_fb_quiesce() has seen the writer idle; if not, the input must be stopped by now (the flush) */
static void d9isp_fb_stop(struct d9isp *isp, bool idle)
{
	unsigned long flags;
	u32 v;

	if (!idle) {
		/* stuck on a frame that never ends (input stopped mid-frame), or waiting for a frame start: drop it */
		isp_wr(isp, D9ISP_FB + FB_CTRL, FB_FLUSH);
		if (readl_poll_timeout(isp->base + D9ISP_FB + FB_CTRL, v, v & FB_FLUSH_DONE, 1000, 100000))
			dev_warn(isp->dev, "writer: no flush done (CTRL %08x)\n", v);
		if (isp->rst_fb) {
			gpiod_set_value_cansleep(isp->rst_fb, 1);
			udelay(2);
			gpiod_set_value_cansleep(isp->rst_fb, 0);
			udelay(2);
		}
	}
	isp_wr(isp, D9ISP_FB + FB_GIE, 0);
	isp_wr(isp, D9ISP_FB + FB_IER, 0);

	spin_lock_irqsave(&isp->qlock, flags);
	isp->fb_running = false;
	spin_unlock_irqrestore(&isp->qlock, flags);
	synchronize_irq(isp->irq_fb);
	/* after the handler is done with ISR (two toggles would set the bits again); IER 0: no new ones */
	d9isp_fb_ack(isp);
}

static void d9isp_return_all(struct d9isp *isp, enum vb2_buffer_state state)
{
	struct d9isp_buffer *b, *n;
	unsigned long flags;

	spin_lock_irqsave(&isp->qlock, flags);
	if (isp->hw_cur)
		vb2_buffer_done(&isp->hw_cur->vb.vb2_buf, state);
	if (isp->hw_next && isp->hw_next != isp->hw_cur)
		vb2_buffer_done(&isp->hw_next->vb.vb2_buf, state);
	isp->hw_cur = NULL;
	isp->hw_next = NULL;
	isp->cur_busy = false;
	list_for_each_entry_safe(b, n, &isp->queued, list) {
		list_del(&b->list);
		vb2_buffer_done(&b->vb.vb2_buf, state);
	}
	spin_unlock_irqrestore(&isp->qlock, flags);
}

/* ---- vb2 ---- */

static int d9isp_queue_setup(struct vb2_queue *q, unsigned int *nbuf, unsigned int *nplanes, unsigned int sizes[],
			     struct device *alloc_devs[])
{
	struct d9isp *isp = vb2_get_drv_priv(q);

	if (*nplanes)
		return sizes[0] < isp->pix.sizeimage ? -EINVAL : 0;
	*nplanes = 1;
	sizes[0] = isp->pix.sizeimage;
	return 0;
}

static int d9isp_buf_prepare(struct vb2_buffer *vb)
{
	struct d9isp *isp = vb2_get_drv_priv(vb->vb2_queue);
	struct d9isp_buffer *b = container_of(to_vb2_v4l2_buffer(vb), struct d9isp_buffer, vb);

	if (vb2_plane_size(vb, 0) < isp->pix.sizeimage)
		return -EINVAL;
	b->addr = vb2_dma_contig_plane_dma_addr(vb, 0);
	vb2_set_plane_payload(vb, 0, isp->pix.sizeimage);
	return 0;
}

static void d9isp_buf_queue(struct vb2_buffer *vb)
{
	struct d9isp *isp = vb2_get_drv_priv(vb->vb2_queue);
	struct d9isp_buffer *b = container_of(to_vb2_v4l2_buffer(vb), struct d9isp_buffer, vb);
	unsigned long flags;

	spin_lock_irqsave(&isp->qlock, flags);
	list_add_tail(&b->list, &isp->queued);
	spin_unlock_irqrestore(&isp->qlock, flags);
}

/* from d9isp_stream(), isp->lock held: the source pad format cannot change until streaming is set (D7) */
int d9isp_check_format(struct d9isp *isp)
{
	const struct v4l2_mbus_framefmt *src = &isp->fmt[1];

	if (src->width != isp->pix.width || src->height != isp->pix.height ||
	    !d9isp_code_fits(isp->vfmt, src->code)) {
		dev_warn(isp->dev, "video %ux%u %p4cc does not fit the ISP output %ux%u code %04x\n",
			 isp->pix.width, isp->pix.height, &isp->pix.pixelformat, src->width, src->height, src->code);
		return -EPIPE;
	}
	return 0;
}

/*
 * Android (AOSP ZynqMP, 2026-12-17): the external camera HAL knows only the video node. A node with aosp,frame-sizes
 * in its DT node lists those sizes (and aosp,frame-rates) and, at stream on, sets the formats the media controller
 * would: the sensor's mode from aosp,sensor-sizes (the first with the aspect ratio of the video size, else the
 * first; the sensor's media bus code stays), the d9isp sink pad = the sensor's format, its source pad = the video
 * size with the code the pixel format needs (the scaler scales). Without the properties nothing changes.
 */
#define D9ISP_AOSP_MAX_SIZES	16
#define D9ISP_AOSP_MAX_RATES	8

static int d9isp_of_u32s(struct d9isp *isp, const char *prop, u32 *v, int max)
{
	struct device_node *np = isp->dev->of_node;
	int n = of_property_count_u32_elems(np, prop);

	if (n <= 0)
		return -ENOTTY;
	n = min(n, max);
	if (of_property_read_u32_array(np, prop, v, n))
		return -ENOTTY;
	return n;
}

/* the aosp,sensor-sizes mode for a video size: the first with its aspect ratio (1 %), else the first */
static int d9isp_aosp_mode(struct d9isp *isp, u32 w, u32 h)
{
	u32 v[2 * D9ISP_AOSP_MAX_SIZES];
	int n = d9isp_of_u32s(isp, "aosp,sensor-sizes", v, ARRAY_SIZE(v));
	int i;

	for (i = 0; i + 1 < n; i += 2) {
		u64 a = (u64)v[i] * h, b = (u64)v[i + 1] * w;

		if (a * 100 >= b * 99 && a * 100 <= b * 101)
			return i / 2;
	}
	return 0;
}

/*
 * The frame rate of a video size: aosp,sensor-rates (one per aosp,sensor-sizes mode: the rate the sensor runs that
 * mode at) for its mode, else the first of aosp,frame-rates; 0: none
 */
static u32 d9isp_aosp_rate(struct d9isp *isp, u32 w, u32 h)
{
	u32 r[D9ISP_AOSP_MAX_SIZES];
	int n = d9isp_of_u32s(isp, "aosp,sensor-rates", r, ARRAY_SIZE(r));
	int m;

	if (n > 0) {
		m = d9isp_aosp_mode(isp, w, h);
		return m < n ? r[m] : r[0];
	}
	n = d9isp_of_u32s(isp, "aosp,frame-rates", r, ARRAY_SIZE(r));
	return n > 0 ? r[0] : 0;
}

/*
 * The rates a video size offers with aosp,sensor-rates: its sensor mode's rate first, then each aosp,frame-rates rate
 * below it; the sensor runs those with a longer vertical blanking (d9isp_aosp_vblank). Until 2026-12-19 only the
 * mode's rate: the IMX519 16:9 mode offered 60 fps only, an app recording at 30 got 60 ("cannot reach fps 30" in the
 * external camera HAL). Returns the count.
 */
static int d9isp_aosp_rates(struct d9isp *isp, u32 w, u32 h, u32 *out, int max)
{
	u32 fr[D9ISP_AOSP_MAX_RATES], mode_rate = d9isp_aosp_rate(isp, w, h);
	int nr = d9isp_of_u32s(isp, "aosp,frame-rates", fr, ARRAY_SIZE(fr));
	int i, j, n = 0;

	if (!mode_rate || max < 1)
		return 0;
	out[n++] = mode_rate;
	for (i = 0; i < nr && n < max; i++) {
		if (!fr[i] || fr[i] >= mode_rate)
			continue;
		for (j = 0; j < n && out[j] != fr[i]; j++)
			;
		if (j == n)
			out[n++] = fr[i];
	}
	return n;
}

/* the rate in effect for the current video size: the one S_PARM picked if this size offers it, else the mode's */
static u32 d9isp_aosp_cur_rate(struct d9isp *isp)
{
	u32 r[D9ISP_AOSP_MAX_RATES + 1];
	int n = d9isp_aosp_rates(isp, isp->pix.width, isp->pix.height, r, ARRAY_SIZE(r));
	int i;

	for (i = 0; i < n; i++)
		if (r[i] == isp->aosp_fps)
			return r[i];
	return n > 0 ? r[0] : 0;
}

static int d9isp_aosp_format(struct d9isp *isp)
{
	struct v4l2_subdev_format sfmt = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
	struct v4l2_subdev_format ifmt = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
	u32 v[2 * D9ISP_AOSP_MAX_SIZES];
	struct v4l2_subdev *sensor;
	struct media_pad *rp;
	int n, best, ret;

	if (!of_property_present(isp->dev->of_node, "aosp,frame-sizes"))
		return 0;
	mutex_lock(&isp->lock);
	sensor = isp->sensor;
	mutex_unlock(&isp->lock);
	rp = media_pad_remote_pad_first(&isp->pads[0]);
	if (!sensor || !rp)
		return -EPIPE;
	sfmt.pad = rp->index;
	ret = v4l2_subdev_call_state_active(sensor, pad, get_fmt, &sfmt);
	if (ret < 0)
		return ret;
	n = d9isp_of_u32s(isp, "aosp,sensor-sizes", v, ARRAY_SIZE(v));
	if (n >= 2) {
		best = 2 * d9isp_aosp_mode(isp, isp->pix.width, isp->pix.height);
		sfmt.format.width = v[best];
		sfmt.format.height = v[best + 1];
		sfmt.format.field = V4L2_FIELD_NONE;
		ret = v4l2_subdev_call_state_active(sensor, pad, set_fmt, &sfmt);
		if (ret < 0) {
			dev_err(isp->dev, "sensor mode %ux%u: %d\n", v[best], v[best + 1], ret);
			return ret;
		}
	}

	ifmt.pad = 0;
	ifmt.format = sfmt.format;
	ret = v4l2_subdev_call_state_active(&isp->sd, pad, set_fmt, &ifmt);
	if (ret < 0)
		return ret;
	ifmt.pad = 1;
	ifmt.format.width = isp->pix.width;
	ifmt.format.height = isp->pix.height;
	ifmt.format.code = isp->vfmt->cmo == 3 ? MEDIA_BUS_FMT_VYYUYY8_1X24 :
			   isp->vfmt->cmo == 2 ? MEDIA_BUS_FMT_UYVY8_1X16 :
			   isp->vfmt->cmo == 1 ? MEDIA_BUS_FMT_VUY8_1X24 :
			   isp->vfmt->ten_bit ? MEDIA_BUS_FMT_RBG101010_1X30 : MEDIA_BUS_FMT_RBG888_1X24;
	ifmt.format.field = V4L2_FIELD_NONE;
	ret = v4l2_subdev_call_state_active(&isp->sd, pad, set_fmt, &ifmt);
	if (ret < 0)
		return ret;
	dev_dbg(isp->dev, "aosp: sensor %ux%u code %04x -> %ux%u code %04x\n", sfmt.format.width,
		sfmt.format.height, sfmt.format.code, ifmt.format.width, ifmt.format.height, ifmt.format.code);
	return 0;
}

/*
 * aosp,sensor-rates: run the sensor mode at the rate S_PARM picked. The sensor's VBLANK default is the mode's own
 * rate; a lower rate stretches the frame to (height + default VBLANK) * mode rate / rate lines, the mode's rate gets
 * the default back (a sensor may keep the last VBLANK when set_fmt does not change its mode). The sensor driver moves
 * its exposure limit with VBLANK, so the AE gets the longer exposures too. A sensor without VBLANK keeps its rate.
 */
static int d9isp_aosp_vblank(struct d9isp *isp)
{
	struct v4l2_subdev_format sfmt = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
	u32 mode_rate, rate;
	struct v4l2_subdev *sensor;
	struct v4l2_ctrl *vb;
	struct media_pad *rp;
	s64 def, val;
	int ret;

	if (!of_property_present(isp->dev->of_node, "aosp,sensor-rates"))
		return 0;
	mode_rate = d9isp_aosp_rate(isp, isp->pix.width, isp->pix.height);
	rate = d9isp_aosp_cur_rate(isp);
	if (!mode_rate || !rate)
		return 0;
	mutex_lock(&isp->lock);
	sensor = isp->sensor;
	mutex_unlock(&isp->lock);
	rp = media_pad_remote_pad_first(&isp->pads[0]);
	if (!sensor || !rp)
		return -EPIPE;
	vb = sensor->ctrl_handler ? v4l2_ctrl_find(sensor->ctrl_handler, V4L2_CID_VBLANK) : NULL;
	if (!vb) {
		if (rate != mode_rate)
			dev_warn(isp->dev, "%s has no VBLANK control: %u fps, not %u\n", sensor->name, mode_rate, rate);
		return 0;
	}
	sfmt.pad = rp->index;
	ret = v4l2_subdev_call_state_active(sensor, pad, get_fmt, &sfmt);
	if (ret < 0)
		return ret;
	v4l2_ctrl_lock(vb);
	def = vb->default_value;
	val = def;
	if (rate < mode_rate)
		val = div_u64(((u64)sfmt.format.height + def) * mode_rate + rate / 2, rate) - sfmt.format.height;
	val = clamp(val, vb->minimum, vb->maximum);
	v4l2_ctrl_unlock(vb);
	ret = v4l2_ctrl_s_ctrl(vb, val);
	if (ret < 0) {
		dev_err(isp->dev, "%s: VBLANK %lld for %u fps: %d\n", sensor->name, val, rate, ret);
		return ret;
	}
	dev_dbg(isp->dev, "aosp: %u fps (mode %u fps): VBLANK %lld (default %lld)\n", rate, mode_rate, val, def);
	return 0;
}

static int d9isp_start_streaming(struct vb2_queue *q, unsigned int count)
{
	struct d9isp *isp = vb2_get_drv_priv(q);
	int ret;

	/* before the pipeline start: its link validation compares the formats */
	ret = d9isp_aosp_format(isp);
	if (ret)
		goto err_bufs;
	ret = d9isp_aosp_vblank(isp);	/* after the sensor mode: set_fmt resets the sensor's VBLANK */
	if (ret)
		goto err_bufs;
	ret = video_device_pipeline_start(&isp->vdev, &isp->pipe);
	if (ret)
		goto err_bufs;

	d9isp_fb_start(isp);
	ret = d9isp_stream(isp, true);		/* checks the format against the ISP output first */
	if (ret)
		goto err_fb;
	return 0;

err_fb:
	d9isp_fb_stop(isp, false);	/* no stream: nothing to wait for */
	video_device_pipeline_stop(&isp->vdev);
err_bufs:
	d9isp_return_all(isp, VB2_BUF_STATE_QUEUED);
	return ret;
}

static void d9isp_stop_streaming(struct vb2_queue *q)
{
	struct d9isp *isp = vb2_get_drv_priv(q);
	bool idle;

	/* the writer first, while frames still arrive: it stops at a frame end (one or two frame times) */
	idle = d9isp_fb_quiesce(isp);
	d9isp_stream(isp, false);
	d9isp_fb_stop(isp, idle);
	d9isp_return_all(isp, VB2_BUF_STATE_ERROR);
	video_device_pipeline_stop(&isp->vdev);
	dev_dbg(isp->dev, "stopped: %u frames, %u dropped\n", isp->frames, isp->dropped);
}

static const struct vb2_ops d9isp_vb2_ops = {
	.queue_setup = d9isp_queue_setup,
	.buf_prepare = d9isp_buf_prepare,
	.buf_queue = d9isp_buf_queue,
	.start_streaming = d9isp_start_streaming,
	.stop_streaming = d9isp_stop_streaming,
};

/* ---- V4L2 ioctls ---- */

static int d9isp_querycap(struct file *file, void *fh, struct v4l2_capability *cap)
{
	struct d9isp *isp = video_drvdata(file);

	strscpy(cap->driver, D9ISP_NAME, sizeof(cap->driver));
	strscpy(cap->card, isp->vdev.name, sizeof(cap->card));
	snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s", dev_name(isp->dev));
	return 0;
}

static int d9isp_enum_fmt(struct file *file, void *fh, struct v4l2_fmtdesc *f)
{
	struct d9isp *isp = video_drvdata(file);
	unsigned int i, n = 0;

	for (i = 0; i < ARRAY_SIZE(d9isp_formats); i++) {
		if (!d9isp_fmt_ok(isp, &d9isp_formats[i]))
			continue;
		if (f->mbus_code && !d9isp_code_fits(&d9isp_formats[i], f->mbus_code))
			continue;
		if (n++ == f->index) {
			f->pixelformat = d9isp_formats[i].fourcc;
			return 0;
		}
	}
	return -EINVAL;
}

static int d9isp_g_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct d9isp *isp = video_drvdata(file);

	f->fmt.pix = isp->pix;
	return 0;
}

static int d9isp_try_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	d9isp_try_pix(video_drvdata(file), &f->fmt.pix, NULL);
	return 0;
}

static int d9isp_s_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct d9isp *isp = video_drvdata(file);

	if (vb2_is_busy(&isp->queue))
		return -EBUSY;
	d9isp_try_pix(isp, &f->fmt.pix, &isp->vfmt);
	isp->pix = f->fmt.pix;
	isp->aosp_fps = 0;	/* the sensor mode's rate until S_PARM picks one (the HAL: S_FMT, then S_PARM) */
	return 0;
}

static int d9isp_enum_framesizes(struct file *file, void *fh, struct v4l2_frmsizeenum *fs)
{
	struct d9isp *isp = video_drvdata(file);

	u32 v[2 * D9ISP_AOSP_MAX_SIZES];
	int n = d9isp_of_u32s(isp, "aosp,frame-sizes", v, ARRAY_SIZE(v));

	if (n >= 2) {	/* Android: the listed sizes */
		if (fs->index >= n / 2 || !d9isp_find_format(isp, fs->pixel_format))
			return -EINVAL;
		fs->type = V4L2_FRMSIZE_TYPE_DISCRETE;
		fs->discrete.width = v[2 * fs->index];
		fs->discrete.height = v[2 * fs->index + 1];
		return 0;
	}
	if (fs->index || !d9isp_find_format(isp, fs->pixel_format))
		return -EINVAL;
	fs->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	fs->stepwise.min_width = 64;
	fs->stepwise.max_width = 8192;
	fs->stepwise.step_width = isp->ppc;
	fs->stepwise.min_height = 64;
	fs->stepwise.max_height = 4320;
	fs->stepwise.step_height = 1;
	return 0;
}

static int d9isp_enum_frameintervals(struct file *file, void *fh, struct v4l2_frmivalenum *fi)
{
	struct d9isp *isp = video_drvdata(file);
	u32 sz[2 * D9ISP_AOSP_MAX_SIZES], fps[D9ISP_AOSP_MAX_RATES];
	int ns = d9isp_of_u32s(isp, "aosp,frame-sizes", sz, ARRAY_SIZE(sz));
	int nr = d9isp_of_u32s(isp, "aosp,frame-rates", fps, ARRAY_SIZE(fps));
	bool per_mode = of_property_present(isp->dev->of_node, "aosp,sensor-rates");
	u32 rate;
	int i;

	if (ns < 0 || (nr < 0 && !per_mode))
		return -ENOTTY;
	if (!d9isp_find_format(isp, fi->pixel_format))
		return -EINVAL;
	for (i = 0; i + 1 < ns; i += 2)
		if (sz[i] == fi->width && sz[i + 1] == fi->height)
			break;
	if (i + 1 >= ns)
		return -EINVAL;
	if (per_mode) {		/* the sensor mode's rate, then the lower aosp,frame-rates */
		u32 r[D9ISP_AOSP_MAX_RATES + 1];
		int n = d9isp_aosp_rates(isp, fi->width, fi->height, r, ARRAY_SIZE(r));

		/*
		 * Off 2026-12-19 (one rate per mode: IMX519 16:9 offered 60 fps only, apps asking 30 got 60):
		 * if (fi->index)
		 *	return -EINVAL;
		 * rate = d9isp_aosp_rate(isp, fi->width, fi->height);
		 */
		if (fi->index >= n)
			return -EINVAL;
		rate = r[fi->index];
	} else {
		if (fi->index >= nr)
			return -EINVAL;
		rate = fps[fi->index];
	}
	if (!rate)
		return -EINVAL;
	fi->type = V4L2_FRMIVAL_TYPE_DISCRETE;
	fi->discrete.numerator = 1;
	fi->discrete.denominator = rate;
	return 0;
}

/*
 * The sensor mode's rate (the writer takes every frame). With aosp,sensor-rates: the rate S_PARM picked for the
 * current video size (the mode's rate or a lower aosp,frame-rates rate, d9isp_aosp_rates); else the listed rate
 * S_PARM picked last, for read back.
 */
static int d9isp_g_parm(struct file *file, void *fh, struct v4l2_streamparm *a)
{
	struct d9isp *isp = video_drvdata(file);
	u32 fps[D9ISP_AOSP_MAX_RATES];
	int nr = d9isp_of_u32s(isp, "aosp,frame-rates", fps, ARRAY_SIZE(fps));

	if (!V4L2_TYPE_IS_CAPTURE(a->type))
		return -EINVAL;
	if (of_property_present(isp->dev->of_node, "aosp,sensor-rates")) {
		/* Off 2026-12-19: u32 rate = d9isp_aosp_rate(isp, isp->pix.width, isp->pix.height); (mode rate only) */
		u32 rate = d9isp_aosp_cur_rate(isp);

		if (!rate)
			return -EINVAL;
		memset(&a->parm.capture, 0, sizeof(a->parm.capture));
		a->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
		a->parm.capture.timeperframe.numerator = 1;
		a->parm.capture.timeperframe.denominator = rate;
		return 0;
	}
	if (nr < 0)
		return nr;
	if (!fps[0])
		return -EINVAL;
	if (!isp->timeperframe.denominator) {
		isp->timeperframe.numerator = 1;
		isp->timeperframe.denominator = fps[0];
	}
	memset(&a->parm.capture, 0, sizeof(a->parm.capture));
	a->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
	a->parm.capture.timeperframe = isp->timeperframe;
	return 0;
}

static int d9isp_s_parm(struct file *file, void *fh, struct v4l2_streamparm *a)
{
	struct d9isp *isp = video_drvdata(file);
	struct v4l2_fract *t = &a->parm.capture.timeperframe;
	u32 fps[D9ISP_AOSP_MAX_RATES], want, best = 0;
	int nr = d9isp_of_u32s(isp, "aosp,frame-rates", fps, ARRAY_SIZE(fps));
	int i;

	if (!V4L2_TYPE_IS_CAPTURE(a->type))
		return -EINVAL;
	/* Off 2026-12-19 (S_PARM now picks a rate of the size, d9isp_aosp_rates):
	 * if (of_property_present(isp->dev->of_node, "aosp,sensor-rates"))
	 *	return d9isp_g_parm(file, fh, a);	// fixed by the sensor mode
	 */
	if (of_property_present(isp->dev->of_node, "aosp,sensor-rates")) {
		u32 r[D9ISP_AOSP_MAX_RATES + 1];
		int n = d9isp_aosp_rates(isp, isp->pix.width, isp->pix.height, r, ARRAY_SIZE(r));

		if (n <= 0)
			return -EINVAL;
		want = (t->numerator && t->denominator) ? DIV_ROUND_CLOSEST(t->denominator, t->numerator) : r[0];
		for (i = 0; i < n; i++)
			if (!best || abs((int)r[i] - (int)want) < abs((int)best - (int)want))
				best = r[i];
		/* the sensor's VBLANK is set at stream on */
		if (best != d9isp_aosp_cur_rate(isp) && vb2_is_streaming(&isp->queue))
			return -EBUSY;
		isp->aosp_fps = best;
		return d9isp_g_parm(file, fh, a);
	}
	if (nr < 0)
		return nr;
	want = (t->numerator && t->denominator) ? DIV_ROUND_CLOSEST(t->denominator, t->numerator) : fps[0];
	for (i = 0; i < nr; i++)
		if (!best || abs((int)fps[i] - (int)want) < abs((int)best - (int)want))
			best = fps[i];
	if (!best)
		return -EINVAL;
	isp->timeperframe.numerator = 1;
	isp->timeperframe.denominator = best;
	return d9isp_g_parm(file, fh, a);
}

/* setters need a file open for writing and the priority (another file may hold V4L2_PRIORITY_RECORD) (D11) */
static long d9isp_vidioc_default(struct file *file, void *fh, bool valid_prio, unsigned int cmd, void *arg)
{
	switch (cmd) {
	case D9ISP_IOC_S_LSC:
	case D9ISP_IOC_S_BNR:
	case D9ISP_IOC_S_GAMMA_LUT:
	case D9ISP_IOC_S_BYPASS:
	case D9ISP_IOC_REG_WRITE:
	case D9ISP_IOC_CLR_ERRORS:
		if (!(file->f_mode & FMODE_WRITE))
			return -EBADF;
		if (!valid_prio)
			return -EBUSY;
		break;
	}
	return d9isp_ioctl(video_drvdata(file), cmd, arg);
}

static const struct v4l2_ioctl_ops d9isp_ioctl_ops = {
	.vidioc_querycap = d9isp_querycap,
	.vidioc_enum_fmt_vid_cap = d9isp_enum_fmt,
	.vidioc_g_fmt_vid_cap = d9isp_g_fmt,
	.vidioc_s_fmt_vid_cap = d9isp_s_fmt,
	.vidioc_try_fmt_vid_cap = d9isp_try_fmt,
	.vidioc_enum_framesizes = d9isp_enum_framesizes,
	.vidioc_enum_frameintervals = d9isp_enum_frameintervals,
	.vidioc_g_parm = d9isp_g_parm,
	.vidioc_s_parm = d9isp_s_parm,
	.vidioc_reqbufs = vb2_ioctl_reqbufs,
	.vidioc_create_bufs = vb2_ioctl_create_bufs,
	.vidioc_prepare_buf = vb2_ioctl_prepare_buf,
	.vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_qbuf = vb2_ioctl_qbuf,
	.vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_expbuf = vb2_ioctl_expbuf,
	.vidioc_streamon = vb2_ioctl_streamon,
	.vidioc_streamoff = vb2_ioctl_streamoff,
	.vidioc_log_status = v4l2_ctrl_log_status,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
	.vidioc_default = d9isp_vidioc_default,
};

static const struct v4l2_file_operations d9isp_fops = {
	.owner = THIS_MODULE,
	.open = v4l2_fh_open,
	.release = vb2_fop_release,
	.unlocked_ioctl = video_ioctl2,
	.poll = vb2_fop_poll,
	.mmap = vb2_fop_mmap,
};

static int d9isp_video_link_validate(struct media_link *link)
{
	return 0;	/* checked at stream start, against the subdev's active source format */
}

static const struct media_entity_operations d9isp_video_entity_ops = {
	.link_validate = d9isp_video_link_validate,
};

int d9isp_video_init(struct d9isp *isp)
{
	struct video_device *vdev = &isp->vdev;
	struct vb2_queue *q = &isp->queue;
	int ret, nr;

	isp->pix.pixelformat = V4L2_PIX_FMT_RGB24;
	isp->pix.width = isp->fmt[1].width;
	isp->pix.height = isp->fmt[1].height;
	d9isp_try_pix(isp, &isp->pix, &isp->vfmt);

	isp->vpad.flags = MEDIA_PAD_FL_SINK | MEDIA_PAD_FL_MUST_CONNECT;
	vdev->entity.ops = &d9isp_video_entity_ops;
	ret = media_entity_pads_init(&vdev->entity, 1, &isp->vpad);
	if (ret)
		return ret;

	q->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	q->io_modes = VB2_MMAP | VB2_DMABUF;
	q->lock = &isp->vlock;
	q->drv_priv = isp;
	q->buf_struct_size = sizeof(struct d9isp_buffer);
	q->ops = &d9isp_vb2_ops;
	q->mem_ops = &vb2_dma_contig_memops;
	/* cached MMAP buffers on request (V4L2_MEMORY_FLAG_NON_COHERENT): the PL writer is not cache coherent */
	q->allow_cache_hints = 1;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
	q->min_reqbufs_allocation = D9ISP_MIN_BUFS;
	q->min_queued_buffers = 1;	/* the writer needs an address before its first frame */
	q->dev = isp->dev;
	ret = vb2_queue_init(q);
	if (ret)
		goto err_entity;

	/* "video_cap" in the name: the board scripts find the capture node by it */
	snprintf(vdev->name, sizeof(vdev->name), "%s video_cap", dev_name(isp->dev));
	vdev->fops = &d9isp_fops;
	vdev->ioctl_ops = &d9isp_ioctl_ops;
	vdev->v4l2_dev = &isp->v4l2_dev;
	vdev->queue = q;
	vdev->lock = &isp->vlock;
	vdev->ctrl_handler = &isp->ctrls;
	vdev->release = video_device_release_empty;
	vdev->vfl_dir = VFL_DIR_RX;
	vdev->device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING | V4L2_CAP_IO_MC;
	video_set_drvdata(vdev, isp);
	/* /dev/video<N> of the device tree alias video<N>, the first free number without one */
	nr = of_alias_get_id(isp->dev->of_node, "video");
	ret = video_register_device(vdev, VFL_TYPE_VIDEO, nr < 0 ? -1 : nr);
	if (ret)
		goto err_entity;

	ret = media_create_pad_link(&isp->sd.entity, 1, &vdev->entity, 0,
				    MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE);
	if (ret)
		goto err_vdev;
	return 0;

err_vdev:
	video_unregister_device(vdev);
err_entity:
	media_entity_cleanup(&vdev->entity);
	return ret;
}

/*
 * Also with the node open or streaming (driver unbind): the queue is released under its lock, which stops a running
 * stream (stop_streaming: sensor, pipeline, writer) and frees the buffers; later ioctls on open files get -ENODEV.
 */
void d9isp_video_cleanup(struct d9isp *isp)
{
	vb2_video_unregister_device(&isp->vdev);
	media_entity_cleanup(&isp->vdev.entity);
}
