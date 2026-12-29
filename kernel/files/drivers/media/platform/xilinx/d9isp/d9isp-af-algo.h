/* SPDX-License-Identifier: GPL-2.0 */
/*
 * d9ISP: auto focus search (contrast maximum), without any hardware or kernel dependency
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * The caller measures the picture's contrast ("merit", any unit, larger = sharper) and passes it to
 * d9isp_af_algo_step(), which says whether to move the lens to a new af->pos. The picture has to be taken with the lens
 * settled there, except with af->quick: then it is the one in which the lens moves, so that a point takes one frame.
 *
 * Full scan: a coarse sweep over the lens range from the nearer end, 16 steps, a new one in every frame (what is
 * measured lies between the last two points), that stops early when it is well past a maximum; a fine scan of a quarter
 * of that step around it, settled; the top of a parabola through the best three points.
 * Then the contrast is watched. After a lasting change of the picture the maximum is searched near the lens position
 * first, outwards in half coarse steps (whole ones if the last scan's maximum was wide); if there is no clear one, or a poor one, a full scan follows.
 * A scan that is cut short leaves the lens at its last place in focus, and watching goes on without a scan while the
 * picture is as sharp as after the last one.
 *
 * Tested in user space: kernel/tests/d9isp_af_algo_test.c.
 */

#ifndef __D9ISP_AF_ALGO_H__
#define __D9ISP_AF_ALGO_H__

#define AF_COARSE_STEPS		16
#define AF_POINTS		(AF_COARSE_STEPS + 2)
#define AF_FINE_MID		(AF_POINTS / 2)
#define AF_NEAR_POINTS		4	/* near search: at most this many to each side, */
#define AF_NEAR_FALL_PCT	105	/* until the best is this much above both sides, */
#define AF_NEAR_PCT		50	/* and a maximum below this share of the last one is not trusted */
#define AF_PAST_PCT		50	/* a point is "past the maximum" below this share of it, */
#define AF_PAST_POINTS		3	/* and this many in a row end the coarse scan */
#define AF_FLAT_PCT		115	/* best / worst below this: nothing to focus on */
#define AF_RETRY_PCT		60	/* contrast after the last move below this share of the scan's: scan again */
#define AF_REF_FRAMES		4
#define AF_CHANGE_PCT		30	/* watching: a picture change, */
#define AF_CHANGE_FRAMES	8	/* lasting this long, */
#define AF_STABLE_PCT		10	/* and the picture still again (frame to frame), */
#define AF_STABLE_FRAMES	4
#define AF_CHANGE_MAX		90	/* or not still for this long */
#define AF_HOLD_FRAMES		20	/* no new scan before this many frames after the last one */

enum d9isp_af_state {
	AF_IDLE,		/* lens left alone */
	AF_COARSE,
	AF_FINE,
	AF_NEAR,
	AF_SETTLE,		/* at the final position, taking the reference */
	AF_WATCH,
};

struct d9isp_af_algo {
	s32 min, max;		/* lens range */
	s32 pos;		/* where the lens is, or has to go */
	enum d9isp_af_state state;
	bool once;		/* a single scan, then AF_IDLE */
	bool quick;		/* measure the next frame, without waiting for the lens */
	bool reached, failed;	/* result of the last scan */

	/* scan: point k is at base + k * step */
	s32 base, step;
	s32 k, dir, lo, hi;	/* current point, direction, measured range of points */
	u64 m[AF_POINTS];
	s32 past;
	bool end;		/* coarse: the lens is at the last point */
	bool whole;		/* coarse: no early end */
	bool retried;
	u64 seen;		/* best contrast of this scan so far, and where */
	s32 seen_pos;

	/* the last place in focus of this picture (known), its contrast (0: measured in another window) */
	bool known;
	s32 known_pos;
	u64 known_ref;

	/* watching */
	u64 best, ref, last;
	u32 n, changed, stable;

	/* the last coarse scan, for the status file */
	s32 c_base, c_step, c_lo, c_hi;
	u64 c_m[AF_POINTS];
	u32 scans, nears;	/* searches, those that ended near the old position */
};

static inline bool d9isp_af_algo_scanning(const struct d9isp_af_algo *a)
{
	return a->state == AF_COARSE || a->state == AF_FINE || a->state == AF_NEAR ||
	       (a->state == AF_SETTLE && a->n == 0);
}

/* point k of the coarse sweep */
static inline s32 d9isp_af_coarse_pos(const struct d9isp_af_algo *a, s32 k)
{
	return min_t(s32, a->min + k * a->step, a->max);
}

static inline s32 d9isp_af_best(const struct d9isp_af_algo *a)
{
	s32 i, b = a->lo;

	for (i = a->lo; i <= a->hi; i++)
		if (a->m[i] > a->m[b])
			b = i;
	return b;
}

/* position of the top of the parabola through point b and its neighbours; point b itself at the end of the range */
static inline s32 d9isp_af_top(const struct d9isp_af_algo *a, s32 b)
{
	s32 pos = a->base + b * a->step;
	s64 l, r, c, den;

	if (b > a->lo && b < a->hi) {
		u64 top = a->m[b];
		unsigned int sh = 0;

		while (top >> sh > 0xfffff)	/* 20 bits are plenty and keep the products small */
			sh++;
		l = a->m[b - 1] >> sh;
		r = a->m[b + 1] >> sh;
		c = a->m[b] >> sh;
		den = 2 * (2 * c - l - r);
		if (den > 0)
			pos += (s32)div64_s64((r - l) * a->step, den);
	}
	return clamp_t(s32, pos, a->min, a->max);
}

static inline void d9isp_af_full(struct d9isp_af_algo *a)
{
	s32 range = a->max - a->min;

	a->state = AF_COARSE;
	a->reached = false;
	a->failed = false;
	a->quick = false;
	a->end = false;
	a->step = max_t(s32, DIV_ROUND_UP(range, AF_COARSE_STEPS), 1);
	/* m[i] is between the points i - 1 and i; the first and the last are at the ends of the range */
	a->base = a->min - a->step / 2;
	a->dir = a->pos - a->min <= a->max - a->pos ? 1 : -1;
	a->k = a->dir > 0 ? 0 : DIV_ROUND_UP(range, a->step);
	a->lo = a->dir > 0 ? a->k : a->k + 1;
	a->hi = a->lo;
	a->past = 0;
	a->best = 0;
	a->seen = 0;
	a->seen_pos = a->pos;
	a->pos = d9isp_af_coarse_pos(a, a->k);
}

/* start a full scan: always moves the lens (to the nearer end of its range) */
static inline void d9isp_af_algo_start(struct d9isp_af_algo *a, bool once)
{
	a->once = once;
	a->whole = false;
	a->scans++;
	d9isp_af_full(a);
}
/* no scan, no watching. A scan under way: the lens goes back to a->pos, its last place in focus or the best so far */
static inline void d9isp_af_algo_stop(struct d9isp_af_algo *a)
{
	if (a->state == AF_COARSE || a->state == AF_FINE || a->state == AF_NEAR) {
		a->pos = a->known ? a->known_pos : a->seen_pos;
		a->ref = a->known_ref;
		a->reached = a->known && a->known_ref;
	} else if (a->state == AF_SETTLE) {		/* the search is done */
		a->ref = a->n ? div64_u64(a->ref, a->n) : a->best;
		a->reached = !a->failed;
		a->known = a->reached;
		a->known_pos = a->pos;
		a->known_ref = a->ref;
	}
	a->state = AF_IDLE;
	a->once = false;
	a->quick = false;
}

/* the lens was moved by hand */
static inline void d9isp_af_algo_manual(struct d9isp_af_algo *a, s32 pos)
{
	a->pos = pos;
	a->reached = false;
	a->failed = false;
	a->known = false;
}

/* the contrast is measured in another part of the picture from now on */
static inline void d9isp_af_algo_window(struct d9isp_af_algo *a)
{
	a->known_ref = 0;
	if (a->state == AF_IDLE)
		a->reached = false;
}

static inline bool d9isp_af_in_range(const struct d9isp_af_algo *a, s32 k)
{
	s32 pos = a->base + k * a->step;

	return k >= 0 && k < AF_POINTS && pos >= a->min && pos <= a->max;
}

static inline bool d9isp_af_goto(struct d9isp_af_algo *a, s32 k)
{
	a->k = k;
	a->pos = a->base + k * a->step;
	return true;
}

static inline bool d9isp_af_settle(struct d9isp_af_algo *a, s32 pos)
{
	a->pos = pos;
	a->state = AF_SETTLE;
	a->n = 0;
	a->ref = 0;
	return true;
}

/* fine: points AF_FINE_MID - 1 .. + 1 around the estimate, then on towards a maximum at the edge */
static inline bool d9isp_af_to_fine(struct d9isp_af_algo *a, s32 top, s32 step, s32 dir)
{
	a->state = AF_FINE;
	a->step = max(step, 1);
	a->base = top - AF_FINE_MID * a->step;
	a->dir = dir;
	a->k = AF_FINE_MID - dir;
	while (!d9isp_af_in_range(a, a->k))
		a->k += dir;
	a->lo = a->k;
	a->hi = a->k;
	return d9isp_af_goto(a, a->k);
}
static inline bool d9isp_af_coarse(struct d9isp_af_algo *a, u64 merit)
{
	s32 b, i, top, next = a->k + a->dir;
	u64 worst;

	i = a->dir > 0 ? a->k : a->k + 1;
	if (a->end)
		i += a->dir;
	a->m[i] = merit;
	a->lo = min(a->lo, i);
	a->hi = max(a->hi, i);
	b = d9isp_af_best(a);
	a->past = merit * 100 < a->m[b] * AF_PAST_PCT ? a->past + 1 : 0;
	if ((a->whole || a->past < AF_PAST_POINTS) && !a->end) {
		a->quick = true;
		a->end = next < 0 || next > DIV_ROUND_UP(a->max - a->min, a->step);
		if (a->end)
			return false;		/* one more picture, at the last point */
		a->k = next;
		a->pos = d9isp_af_coarse_pos(a, next);
		return true;
	}
	a->quick = false;
	a->c_base = a->base;
	a->c_step = a->step;
	a->c_lo = a->lo;
	a->c_hi = a->hi;
	worst = a->m[b];
	for (i = a->lo; i <= a->hi; i++) {
		a->c_m[i] = a->m[i];
		worst = min(worst, a->m[i]);
	}
	a->best = a->m[b];
	a->failed = a->best * 100 <= worst * AF_FLAT_PCT;
	top = d9isp_af_top(a, b);
	if (a->failed)
		return d9isp_af_settle(a, top);

	return d9isp_af_to_fine(a, top, a->step / 4, -a->dir);	/* the lens stands past the maximum: the near side first */
}

static inline bool d9isp_af_fine(struct d9isp_af_algo *a, u64 merit)
{
	s32 b, next = a->k + a->dir;

	a->m[a->k] = merit;
	a->lo = min(a->lo, a->k);
	a->hi = max(a->hi, a->k);
	if (abs(next - AF_FINE_MID) <= 1 && d9isp_af_in_range(a, next))
		return d9isp_af_goto(a, next);
	b = d9isp_af_best(a);
	if (b == a->lo && d9isp_af_in_range(a, a->lo - 1))
		return d9isp_af_goto(a, a->lo - 1);
	if (b == a->hi && d9isp_af_in_range(a, a->hi + 1))
		return d9isp_af_goto(a, a->hi + 1);
	/* the coarse scan's best stays the yardstick: far less now means that the picture changed in between */
	a->best = max(a->best, a->m[b]);
	return d9isp_af_settle(a, d9isp_af_top(a, b));
}

/* the last coarse scan's maximum was wide: the contrast two points beside it hardly lower */
static inline bool d9isp_af_wide(const struct d9isp_af_algo *a)
{
	s32 i, b = a->c_lo;

	for (i = a->c_lo; i <= a->c_hi; i++)
		if (a->c_m[i] > a->c_m[b])
			b = i;
	return max(a->c_m[max(b - 2, a->c_lo)], a->c_m[min(b + 2, a->c_hi)]) * AF_FLAT_PCT > a->c_m[b] * 100;
}
/*
 * The picture has changed: search from the present position (merit: the contrast there) outwards. false: the last
 * place in focus is not known, a full scan is needed.
 */
static inline bool d9isp_af_algo_near(struct d9isp_af_algo *a, u64 merit)
{
	if (!a->known || !a->known_ref || a->pos != a->known_pos)
		return false;
	a->step = max_t(s32, DIV_ROUND_UP(a->max - a->min, AF_COARSE_STEPS) / (d9isp_af_wide(a) ? 1 : 2), 1);
	a->base = a->pos - AF_FINE_MID * a->step;
	a->k = AF_FINE_MID;
	a->dir = a->pos - a->min <= a->max - a->pos ? 1 : -1;	/* the side with more room first */
	if (!d9isp_af_in_range(a, a->k + a->dir))
		return false;
	merit = min_t(u64, merit, 1ULL << 50);
	a->state = AF_NEAR;
	a->once = false;
	a->quick = false;
	a->reached = false;
	a->failed = false;
	a->retried = false;
	a->known = false;		/* it was the other picture's */
	a->lo = a->k;
	a->hi = a->k;
	a->m[a->k] = merit;
	a->seen = merit;
	a->seen_pos = a->pos;
	a->scans++;
	return d9isp_af_goto(a, a->k + a->dir);
}

static inline bool d9isp_af_near(struct d9isp_af_algo *a, u64 merit)
{
	bool lo_end, hi_end, lo_low, hi_low;
	s32 b, next;

	a->m[a->k] = merit;
	a->lo = min(a->lo, a->k);
	a->hi = max(a->hi, a->k);
	b = d9isp_af_best(a);
	lo_end = !d9isp_af_in_range(a, a->lo - 1);
	hi_end = !d9isp_af_in_range(a, a->hi + 1);
	lo_low = a->m[a->lo] * AF_NEAR_FALL_PCT < a->m[b] * 100;
	hi_low = a->m[a->hi] * AF_NEAR_FALL_PCT < a->m[b] * 100;

	/* uphill first; then on until the contrast has clearly fallen on both sides */
	if (b == a->lo && !lo_end)
		next = a->lo - 1;
	else if (b == a->hi && !hi_end)
		next = a->hi + 1;
	else if (!lo_low && !lo_end)
		next = a->lo - 1;
	else if (!hi_low && !hi_end)
		next = a->hi + 1;
	else
		next = AF_FINE_MID;
	if (next != AF_FINE_MID && abs(next - AF_FINE_MID) <= AF_NEAR_POINTS)
		return d9isp_af_goto(a, next);
	if (next != AF_FINE_MID || (!lo_low && !hi_low) || a->m[b] * 100 < a->known_ref * AF_NEAR_PCT) {
		a->whole = true;	/* the contrast near here is known: no early end there */
		d9isp_af_full(a);
		return true;
	}
	a->nears++;
	a->best = a->m[b];
	if (b == a->lo || b == a->hi)		/* at the end of the lens range */
		return d9isp_af_to_fine(a, d9isp_af_top(a, b), DIV_ROUND_UP(a->max - a->min, AF_COARSE_STEPS) / 4,
					b == a->lo ? -1 : 1);
	return d9isp_af_settle(a, d9isp_af_top(a, b));
}

static inline bool d9isp_af_differs(u64 a, u64 b, u32 pct)
{
	return (a > b ? a - b : b - a) * 100 > b * pct;
}

static inline bool d9isp_af_watch(struct d9isp_af_algo *a, u64 merit)
{
	a->n++;
	a->stable = d9isp_af_differs(merit, a->last, AF_STABLE_PCT) ? 0 : a->stable + 1;
	a->last = merit;
	if (!d9isp_af_differs(merit, a->ref, AF_CHANGE_PCT)) {
		a->changed = 0;
		a->ref = a->ref - (a->ref >> 5) + (merit >> 5);		/* slow drift is not a change */
		return false;
	}
	a->changed++;
	if (a->n < AF_HOLD_FRAMES || a->changed < AF_CHANGE_FRAMES ||
	    (a->stable < AF_STABLE_FRAMES && a->changed < AF_CHANGE_MAX))
		return false;
	if (d9isp_af_algo_near(a, merit))
		return true;
	a->retried = false;
	a->known = false;
	d9isp_af_algo_start(a, false);
	return true;
}

/* watch on without a scan, if the lens stands where the last one ended and the picture is as sharp as then */
static inline bool d9isp_af_algo_resume(struct d9isp_af_algo *a, u64 merit)
{
	if (a->state != AF_IDLE || !a->reached || d9isp_af_differs(merit, a->ref, AF_CHANGE_PCT))
		return false;
	a->state = AF_WATCH;
	a->once = false;
	a->last = merit;
	a->n = 0;
	a->changed = 0;
	a->stable = 0;
	return true;
}

/* one measurement at a->pos; true: move the lens to the new a->pos, and let it settle before the next one if !a->quick */
static inline bool d9isp_af_algo_step(struct d9isp_af_algo *a, u64 merit)
{
	merit = min_t(u64, merit, 1ULL << 50);	/* room for the per cent products */
	if ((a->state == AF_COARSE || a->state == AF_FINE || a->state == AF_NEAR) && merit > a->seen) {
		a->seen = merit;
		a->seen_pos = a->pos;
		if (a->quick && !a->end)	/* taken on the way */
			a->seen_pos -= a->dir * (a->step / 2);
	}
	switch (a->state) {
	case AF_COARSE:
		return d9isp_af_coarse(a, merit);
	case AF_FINE:
		return d9isp_af_fine(a, merit);
	case AF_NEAR:
		return d9isp_af_near(a, merit);
	case AF_SETTLE:
		a->ref += merit;
		if (++a->n < AF_REF_FRAMES)
			return false;
		a->ref = div64_u64(a->ref, AF_REF_FRAMES);
		if (!a->failed && !a->retried && a->ref * 100 < a->best * AF_RETRY_PCT) {
			a->retried = true;		/* the picture changed during the scan */
			a->known = false;
			d9isp_af_algo_start(a, a->once);
			return true;
		}
		a->retried = false;
		a->reached = !a->failed;
		a->known = a->reached;
		a->known_pos = a->pos;
		a->known_ref = a->ref;
		a->state = a->once ? AF_IDLE : AF_WATCH;
		a->once = false;
		a->last = merit;
		a->n = 0;
		a->changed = 0;
		a->stable = 0;
		return false;
	case AF_WATCH:
		return d9isp_af_watch(a, merit);
	default:
		return false;
	}
}

#endif /* __D9ISP_AF_ALGO_H__ */
