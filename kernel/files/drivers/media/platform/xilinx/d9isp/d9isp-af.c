// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: auto focus
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * The d9isp_af block (docs/ISP_AF.md) measures the horizontal contrast of every frame in a grid of zones. It has no
 * interrupt of its own: at the frame start that raises AE's frame interrupt the sums of the finished frame become
 * readable. The interrupt thread turns them into one number, runs the search (d9isp-af-algo.h) and moves the lens:
 * a V4L2 lens subdev (MEDIA_ENT_F_LENS with V4L2_CID_FOCUS_ABSOLUTE) that the sensor's device tree node names with
 * "lens-focus". The lens driver stays the only I2C master of the lens.
 *
 * Controls: V4L2_CID_FOCUS_AUTO (continuous), V4L2_CID_FOCUS_ABSOLUTE (lens units, manual), V4L2_CID_AUTO_FOCUS_START /
 * STOP / STATUS (single scan), V4L2_LOCK_FOCUS of V4L2_CID_3A_LOCK (continuous focus: a scan ends, none starts; for a
 * photo) and the D9ISP_CID_AF_* window. On a bitstream without the block only FOCUS_ABSOLUTE is
 * there. The lens is powered while the pipeline streams; positions set before are used at the next stream start.
 */

#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/pm_runtime.h>

#include "d9isp.h"

#define AF_GRID			4	/* zones per direction */
#define AF_SETTLE_US		15000	/* lens movement (one scan step) */
#define AF_START_FRAMES		30	/* first scan: wait for AE at most this long */

static inline struct d9isp *af_ctrl_to_isp(struct v4l2_ctrl *ctrl)
{
	return container_of(ctrl->handler, struct d9isp, ctrls);
}

static inline u32 af_rd(struct d9isp *isp, u32 reg)
{
	return isp_rd(isp, D9ISP_AF + reg);
}

static inline void af_wr(struct d9isp *isp, u32 reg, u32 val)
{
	isp_wr(isp, D9ISP_AF + reg, val);
}

/* the lens driver can be unbound on its own (sysfs): the lens then leaves the V4L2 device without a word to us */
static bool d9isp_af_lens_ok(struct d9isp *isp)
{
	struct v4l2_subdev *sd;

	if (!isp->af.lens)
		return false;
	v4l2_device_for_each_subdev(sd, &isp->v4l2_dev)
		if (sd == isp->af.lens)
			return true;
	isp->af.lens = NULL;
	isp->af.lens_focus = NULL;
	isp->af.powered = false;
	return false;
}

/* move the lens to af->algo.pos (only while it has power); isp->lock held */
static void d9isp_af_move(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	int ret;

	if (!d9isp_af_lens_ok(isp) || !af->powered)
		return;
	ret = v4l2_ctrl_s_ctrl(af->lens_focus, af->algo.pos);
	af->moves++;
	/* this frame and those exposed while the lens moved are not measured */
	af->skip = 1 + DIV_ROUND_UP(AF_SETTLE_US + af->period_us / 2, max(af->period_us, 1000u));
	if (ret) {
		af->errors++;
		af->last_err = ret;
		dev_warn_ratelimited(isp->dev, "lens position %d: %d\n", af->algo.pos, ret);
	}
}

/* a move of the search */
static void d9isp_af_scan_move(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;

	d9isp_af_move(isp);
	if (af->algo.quick)
		af->skip = 0;			/* the sweep: a point per frame */
	else if (af->algo.state == AF_COARSE)
		af->skip++;			/* its start: up to the whole range at once */
}

/* zone grid from the AF window controls and the frame size; taken over by the block at the next frame start */
static void d9isp_af_window(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	u32 w = isp->fmt[0].width, h = isp->fmt[0].height;
	u32 zw = max(ALIGN_DOWN(w * af->win[0]->val / (100 * AF_GRID), 4), 16u);
	u32 zh = max(h * af->win[0]->val / (100 * AF_GRID), 1u);
	s32 x0 = (s32)(w * af->win[1]->val / 100) - (s32)(zw * AF_GRID / 2);
	s32 y0 = (s32)(h * af->win[2]->val / 100) - (s32)(zh * AF_GRID / 2);

	x0 = ALIGN_DOWN(clamp_t(s32, x0, 0, max_t(s32, w - zw * AF_GRID, 0)), 4);
	y0 = clamp_t(s32, y0, 0, max_t(s32, h - zh * AF_GRID, 0));
	if (af->win_reg != ((y0 << 16) | x0) || af->zone_reg != ((zh << 16) | zw))
		d9isp_af_algo_window(&af->algo);
	af->win_reg = (y0 << 16) | x0;
	af->zone_reg = (zh << 16) | zw;
	af_wr(isp, AF_WIN, af->win_reg);
	af_wr(isp, AF_ZONE, af->zone_reg);
	af_wr(isp, AF_GRID_N, (AF_GRID << 4) | AF_GRID);
	af->skip = max(af->skip, 2u);
}

static bool d9isp_af_auto(struct d9isp *isp)
{
	return isp->af.focus_auto && isp->af.focus_auto->val;
}

/* a scan, now or (not streaming, AE still settling) as soon as frames can be used */
static void d9isp_af_scan(struct d9isp *isp, bool once)
{
	struct d9isp_af *af = &isp->af;

	af->request = true;
	af->once = once;
	af->keep = false;
}

/* continuous focus begins: without a scan if the picture is still as sharp as after the last one */
static void d9isp_af_resume(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;

	if (af->request)
		return;
	d9isp_af_scan(isp, false);
	af->keep = true;
}

/* no scan, no watching; the lens rests where it is in focus */
static void d9isp_af_halt(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	s32 pos = af->algo.pos;

	af->request = false;
	d9isp_af_algo_stop(&af->algo);
	if (af->algo.pos == pos)
		return;
	d9isp_af_move(isp);
	if (!d9isp_af_auto(isp))
		__v4l2_ctrl_s_ctrl(af->focus, af->algo.pos);
}

/*
 * One frame: the contrast of the zones, normalised by the square of the green mean (it grows with the exposure
 * squared, and AE goes on during a scan). -> false: the sums belong to two frames.
 */
static bool d9isp_af_measure(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	u32 frames = af_rd(isp, AF_FRAMES), zone = af_rd(isp, AF_ZONE);
	u64 fine = 0, coarse = 0, luma = 0;
	unsigned int x, y;
	u32 mean;

	for (y = 0; y < AF_GRID; y++)
		for (x = 0; x < AF_GRID; x++) {
			unsigned int z = 8 * y + x;

			af->zone[AF_GRID * y + x] = af_rd(isp, AF_SUM_FINE(z));
			fine += af->zone[AF_GRID * y + x];
			coarse += af_rd(isp, AF_SUM_COARSE(z));
			luma += af_rd(isp, AF_SUM_LUMA(z));
		}
	if (af_rd(isp, AF_FRAMES) != frames || frames == af->frames)
		return false;
	af->frames = frames;
	/* green mean, 1/16 codes: a sample per 2 pixels (4 at 4 pixels per clock) */
	mean = div64_u64(luma << (isp->ppc == 4 ? 6 : 5), (u64)(zone >> 16) * (zone & 0xffff) * AF_GRID * AF_GRID ?: 1);
	af->mean = mean;
	af->fine = fine;
	af->coarse = coarse;
	/* the wide filter still sees a picture far out of focus, where the fine one is down to the noise */
	af->merit = div64_u64((fine + coarse) << 20, (u64)mean * mean + 256);
	return true;
}

/* frame interrupt thread, isp->lock held */
void d9isp_af_frame(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	ktime_t now = ktime_get();
	s64 us = ktime_us_delta(now, af->t_frame);
	u32 scans;

	af->t_frame = now;
	if (us > 1000 && us < 1000000)
		af->period_us = us;
	if (!isp->streaming || !(isp->present & BIT(D9ISP_BLK_AF)) || !af->powered)
		return;
	af->since_start++;
	if (af->skip) {
		af->skip--;
		return;
	}
	if (!d9isp_af_measure(isp))
		return;

	if (af->request) {
		/* after a stream start: AE first (the contrast of clipped or black pictures says nothing) */
		if (af->since_start < AF_START_FRAMES && !(isp_rd(isp, D9ISP_AE + AE_STATUS) & AE_ST_CONVERGED))
			return;
		af->request = false;
		if (af->keep && d9isp_af_algo_resume(&af->algo, af->merit))
			return;
		af->t_scan = now;
		if (!af->keep || !d9isp_af_algo_near(&af->algo, af->merit))
			d9isp_af_algo_start(&af->algo, af->once);
		d9isp_af_scan_move(isp);
		return;
	}
	if (af->algo.state == AF_IDLE)
		return;
	if (af->algo.state == AF_WATCH && af->lock->cur.val)
		return;
	scans = af->algo.scans;
	if (d9isp_af_algo_step(&af->algo, af->merit)) {
		if (af->algo.scans != scans)
			af->t_scan = now;	/* a new scan started by a change of the picture */
		d9isp_af_scan_move(isp);
	} else if (af->algo.state == AF_SETTLE && af->algo.n == 1) {
		af->scan_ms = ktime_ms_delta(now, af->t_scan);
	} else if (af->algo.state == AF_IDLE && !d9isp_af_auto(isp)) {
		__v4l2_ctrl_s_ctrl(af->focus, af->algo.pos);	/* single scan done */
	}
}

/* stream start: lens power, block set-up; isp->lock held, before the sensor starts */
void d9isp_af_start(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	int ret;

	af->t_frame = ktime_get();
	af->since_start = 0;
	af->skip = 2;
	af->period_us = 33333;
	if (isp->present & BIT(D9ISP_BLK_AF)) {
		u32 bayer = isp->bayer->val ? isp->bayer->val - 1 : d9isp_bayer_of_code(isp->fmt[0].code);

		d9isp_af_window(isp);
		/* clipped pixels: AE's level (it sits after AWB's black level as this block does) */
		af_wr(isp, AF_SAT_TH, isp_rd(isp, D9ISP_AE + AE_SAT) & 0x3ff);
		af_wr(isp, AF_CTRL, AF_CTRL_ENABLE | AF_CTRL_SAT | FIELD_PREP(AF_CTRL_BAYER, bayer));
		af->frames = af_rd(isp, AF_FRAMES);
	}
	if (!d9isp_af_lens_ok(isp))
		return;
	/* powers the lens and drives it to its last position */
	ret = pm_runtime_resume_and_get(af->lens->dev);
	if (ret) {
		af->errors++;
		af->last_err = ret;
		dev_warn(isp->dev, "lens %s: no power (%d), no focus control\n", af->lens->name, ret);
		return;
	}
	af->powered = true;
	d9isp_af_move(isp);
	if (d9isp_af_auto(isp))
		d9isp_af_resume(isp);
}

/* isp->lock held, the sensor is stopped */
void d9isp_af_stop(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;

	if (isp->present & BIT(D9ISP_BLK_AF))
		af_wr(isp, AF_CTRL, 0);
	d9isp_af_halt(isp);
	if (d9isp_af_lens_ok(isp) && af->powered)
		pm_runtime_put(af->lens->dev);
	af->powered = false;
}

/* the CFA phase control changed while streaming */
void d9isp_af_bayer(struct d9isp *isp, u32 bayer)
{
	if (isp->present & BIT(D9ISP_BLK_AF))
		d9isp_reg_update(isp, D9ISP_AF + AF_CTRL, AF_CTRL_BAYER, FIELD_PREP(AF_CTRL_BAYER, bayer));
}

/* all subdevs are there: the lens is the one the sensor's notifier brought ("lens-focus"); isp->lock held */
void d9isp_af_bind(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;
	struct v4l2_subdev *sd, *lens = NULL;
	struct v4l2_ctrl *f;

	v4l2_device_for_each_subdev(sd, &isp->v4l2_dev)
		if (sd->entity.function == MEDIA_ENT_F_LENS && sd->ctrl_handler && sd->dev) {
			lens = sd;
			break;
		}
	if (!lens || lens == af->lens)
		return;
	f = v4l2_ctrl_find(lens->ctrl_handler, V4L2_CID_FOCUS_ABSOLUTE);
	if (!f)
		return;
	af->algo.min = f->minimum;
	af->algo.max = f->maximum;
	af->algo.pos = clamp_t(s64, af->algo.pos, f->minimum, f->maximum);
	__v4l2_ctrl_modify_range(af->focus, f->minimum, f->maximum, f->step ?: 1, f->default_value);
	/* after the range: a clamped value must not reach the lens before it has power (d9isp_af_move checks) */
	af->lens_focus = f;
	af->lens = lens;
	__v4l2_ctrl_grab(af->focus, false);
	if (af->focus_auto)
		__v4l2_ctrl_grab(af->focus_auto, false);
	dev_info(isp->dev, "lens %s: position %lld..%lld, %s\n", lens->name, f->minimum, f->maximum,
		 af->focus_auto ? "auto focus" : "manual focus only (no AF block in this bitstream)");
}

/* the sensor (and its lens) goes away; isp->lock held */
void d9isp_af_unbind(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;

	if (d9isp_af_lens_ok(isp) && af->powered)
		pm_runtime_put(af->lens->dev);
	af->powered = false;
	af->lens = NULL;
	af->lens_focus = NULL;
	d9isp_af_algo_stop(&af->algo);
	__v4l2_ctrl_grab(af->focus, true);
	if (af->focus_auto)
		__v4l2_ctrl_grab(af->focus_auto, true);
}

static u32 d9isp_af_status(struct d9isp *isp)
{
	struct d9isp_af *af = &isp->af;

	/* settling: the result comes with its end; idle in between would look like a scan without a result */
	if (af->request || d9isp_af_algo_scanning(&af->algo) || af->algo.state == AF_SETTLE)
		return V4L2_AUTO_FOCUS_STATUS_BUSY;
	if (af->algo.failed)
		return V4L2_AUTO_FOCUS_STATUS_FAILED;
	return af->algo.reached ? V4L2_AUTO_FOCUS_STATUS_REACHED : V4L2_AUTO_FOCUS_STATUS_IDLE;
}

void d9isp_af_fill_status(struct d9isp *isp, struct d9isp_status *st)
{
	struct d9isp_af *af = &isp->af;

	st->af_status = d9isp_af_status(isp);
	st->af_position = af->algo.pos;
	st->af_scans = af->algo.scans;
	st->af_contrast = min_t(u64, af->merit, U32_MAX);
}

/* the handler's lock (isp->lock) is held in both */
static int d9isp_af_g_ctrl(struct v4l2_ctrl *ctrl)
{
	struct d9isp *isp = af_ctrl_to_isp(ctrl);

	if (ctrl->id == V4L2_CID_AUTO_FOCUS_STATUS)
		ctrl->val = d9isp_af_status(isp);
	else if (ctrl->id == V4L2_CID_FOCUS_AUTO)	/* cluster master: where auto focus has the lens */
		isp->af.focus->val = isp->af.algo.pos;
	return 0;
}

static int d9isp_af_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct d9isp *isp = af_ctrl_to_isp(ctrl);
	struct d9isp_af *af = &isp->af;

	switch (ctrl->id) {
	case V4L2_CID_FOCUS_AUTO:		/* cluster master, FOCUS_ABSOLUTE with it */
		if (ctrl->val) {
			if (!ctrl->is_new || ctrl->val == ctrl->cur.val)
				return 0;
			if (af->algo.state != AF_IDLE)
				af->algo.once = false;	/* a single scan under way: watching after it */
			else
				d9isp_af_resume(isp);
			return 0;
		}
		fallthrough;
	case V4L2_CID_FOCUS_ABSOLUTE:
		if (ctrl->id == V4L2_CID_FOCUS_AUTO || af->focus->is_new) {
			s32 pos = af->algo.pos;

			af->request = false;
			d9isp_af_algo_stop(&af->algo);
			if (af->focus->val == pos)	/* auto focus off only: the lens rests where it is in focus */
				af->focus->val = af->algo.pos;
			else if (af->focus->val != af->algo.pos)
				d9isp_af_algo_manual(&af->algo, af->focus->val);
			if (af->algo.pos != pos)
				d9isp_af_move(isp);
		}
		return 0;
	case V4L2_CID_AUTO_FOCUS_START:
		if (!af->lens || !isp->streaming)
			return -EBUSY;
		d9isp_af_scan(isp, !d9isp_af_auto(isp));
		return 0;
	case V4L2_CID_AUTO_FOCUS_STOP:
		d9isp_af_halt(isp);
		return 0;
	case D9ISP_CID_AF_WINDOW:		/* cluster master: size, centre x, centre y */
		if (isp->streaming) {
			d9isp_af_window(isp);
			if (d9isp_af_auto(isp) && af->powered)
				d9isp_af_scan(isp, false);
		}
		return 0;
	}
	return 0;
}

static const struct v4l2_ctrl_ops d9isp_af_ctrl_ops = {
	.g_volatile_ctrl = d9isp_af_g_ctrl,
	.s_ctrl = d9isp_af_s_ctrl,
};

/* range and use of the focus controls: when a lens is bound */
void d9isp_af_ctrls_init(struct d9isp *isp)
{
	static const struct { u32 id; const char *name; s32 min, max, def; } win[3] = {
		{ D9ISP_CID_AF_WINDOW,   "AF Window Size %",     10, 100, 50 },
		{ D9ISP_CID_AF_CENTER_X, "AF Window Centre X %", 0, 100, 50 },
		{ D9ISP_CID_AF_CENTER_Y, "AF Window Centre Y %", 0, 100, 50 },
	};
	struct v4l2_ctrl_handler *h = &isp->ctrls;
	struct d9isp_af *af = &isp->af;
	unsigned int i;

	af->algo.max = 1023;
	if (isp->present & BIT(D9ISP_BLK_AF))
		af->focus_auto = v4l2_ctrl_new_std(h, &d9isp_af_ctrl_ops, V4L2_CID_FOCUS_AUTO, 0, 1, 1, 1);
	af->focus = v4l2_ctrl_new_std(h, &d9isp_af_ctrl_ops, V4L2_CID_FOCUS_ABSOLUTE, 0, 1023, 1, 0);
	if (isp->present & BIT(D9ISP_BLK_AF)) {
		struct v4l2_ctrl *st;

		v4l2_ctrl_new_std(h, &d9isp_af_ctrl_ops, V4L2_CID_AUTO_FOCUS_START, 0, 0, 0, 0);
		v4l2_ctrl_new_std(h, &d9isp_af_ctrl_ops, V4L2_CID_AUTO_FOCUS_STOP, 0, 0, 0, 0);
		af->lock = v4l2_ctrl_new_std(h, &d9isp_af_ctrl_ops, V4L2_CID_3A_LOCK, 0, V4L2_LOCK_FOCUS, 0, 0);
		st = v4l2_ctrl_new_std(h, &d9isp_af_ctrl_ops, V4L2_CID_AUTO_FOCUS_STATUS, 0,
				       V4L2_AUTO_FOCUS_STATUS_BUSY | V4L2_AUTO_FOCUS_STATUS_REACHED |
				       V4L2_AUTO_FOCUS_STATUS_FAILED, 0, 0);
		if (st)
			st->flags |= V4L2_CTRL_FLAG_VOLATILE | V4L2_CTRL_FLAG_READ_ONLY;
		for (i = 0; i < ARRAY_SIZE(win); i++) {
			struct v4l2_ctrl_config cfg = {
				.ops = &d9isp_af_ctrl_ops, .id = win[i].id, .name = win[i].name,
				.type = V4L2_CTRL_TYPE_INTEGER, .min = win[i].min, .max = win[i].max, .step = 1,
				.def = win[i].def,
			};

			af->win[i] = v4l2_ctrl_new_custom(h, &cfg, NULL);
		}
	}
	if (h->error)
		return;
	if (af->focus_auto) {
		v4l2_ctrl_auto_cluster(2, &af->focus_auto, 0, true);
		v4l2_ctrl_cluster(ARRAY_SIZE(af->win), af->win);
		v4l2_ctrl_grab(af->focus_auto, true);
	}
	v4l2_ctrl_grab(af->focus, true);
}

/* sysfs af_status: state, the last scan's points, the zones; isp->lock held */
ssize_t d9isp_af_show(struct d9isp *isp, char *buf)
{
	static const char * const state[] = { "idle", "coarse scan", "fine scan", "near search", "settling", "watching" };
	struct d9isp_af *af = &isp->af;
	struct d9isp_af_algo *a = &af->algo;
	ssize_t n;
	s32 i;

	n = sysfs_emit(buf, "lens %s, position %d (%d..%d), moves %u, errors %u (last %d)\n",
		       d9isp_af_lens_ok(isp) ? af->lens->name : "none", a->pos, a->min, a->max, af->moves, af->errors,
		       af->last_err);
	if (!(isp->present & BIT(D9ISP_BLK_AF)))
		return n;
	n += sysfs_emit_at(buf, n, "%s%s, %s, scans %u, last scan %u ms, frame %u us, near %u\n", d9isp_af_auto(isp) ? "auto, " : "",
			   state[a->state], a->reached ? "in focus" : a->failed ? "no contrast" : "no result", a->scans,
			   af->scan_ms, af->period_us, a->nears);
	n += sysfs_emit_at(buf, n, "contrast %llu (reference %llu), fine %llu, coarse %llu, green mean %u/16, frame %u\n",
			   af->merit, a->ref, af->fine, af->coarse, af->mean, af->frames);
	n += sysfs_emit_at(buf, n, "last scan:");
	for (i = a->c_lo; a->c_step && i <= a->c_hi; i++)
		n += sysfs_emit_at(buf, n, " %d:%llu", clamp(a->c_base + i * a->c_step, a->min, a->max),
				   a->c_m[i]);
	n += sysfs_emit_at(buf, n, "\nzones:");
	for (i = 0; i < AF_GRID * AF_GRID; i++)
		n += sysfs_emit_at(buf, n, "%s %u", i && i % AF_GRID == 0 ? " /" : "", af->zone[i]);
	n += sysfs_emit_at(buf, n, "\n");
	return n;
}
