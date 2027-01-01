// SPDX-License-Identifier: GPL-2.0
/*
 * DRM/KMS driver for the ZynqMP PL display compositor IP (hdl/pl_compositor/pl_compositor.v; board independent,
 * used in the ZCU104 design zcu104_vcu, meant for KV260 and other ZynqMP boards too).
 *
 * The compositor reads its layers (DRM planes: layer 0 = primary at the bottom, fixed z-order) line by line from
 * memory, blends them (pre-multiplied, coverage or none, plus plane alpha) over a background colour and drives the
 * ZynqMP DPSUB live video input with its own timing on the PS DP video clock. The DPSUB (zynqmp-dpsub with its
 * live video port connected in the DT graph) is then only a DRM bridge behind this CRTC: DP link, EDID/HPD, AUX
 * (DDC/CI backlight), audio. A one-format bridge in front of it makes the bus format RGB888 (the DPSUB's live
 * input list starts with RGB666, and the first bridge takes the first entry).
 *
 * Layer registers are shadowed in hardware: the CRTC flush sets COMMIT, the core copies all layers to its active
 * set at the next vertical blanking and raises COMMIT_DONE, which completes the page flip event. Modes up to the
 * line buffer width (4096 in zcu104_vcu) and a 300 MHz pixel clock (every mode the DPSUB drives: 3840x2160@30,
 * 2560x1440@60, 1920x1200, ...), commits within the line fetch budget (fetch_mbps). Modes need 3 or more
 * blanking lines (2026-12-21: cores from that date copy a commit layer by layer and close the commit window a
 * line earlier; older cores needed 2). No rotation; framebuffer pitches must be multiples of 16 bytes. Buffers must be physically contiguous (GEM DMA):
 * a dma-buf that is not fails to import, and Android's drm_hwcomposer composes that layer on the GPU instead.
 *
 * YUV planes (2026-12-19, cores whose CONFIG reports NYUV > 0: layers 0 .. NYUV-1): NV12, NV21, NV16, NV61 (two
 * planes, the same pitch) and YUYV, YVYU, UYVY, VYUY, converted to RGB by the core while it fetches a row
 * (COLOR_ENCODING BT.601 / BT.709, COLOR_RANGE limited / full). Source x even; NV12 / NV21 source y even; plane 0
 * and plane 1 with the same offset within 16 bytes. The VCU decoder's NV12 output can then go on a plane instead
 * of through the GPU.
 *
 * Scaling (2026-12-25, cores whose CONFIG reports a scaler; others refuse scaled planes): one bilinear scaler that all
 * planes share, up any factor, down to 1/15.99. A scaled plane costs two source rows and its width in clocks per line
 * of the fetch budget. Such a core's planes have the SCALING_FILTER property (Default only): Android's drm_hwcomposer
 * then gives them the layers that need scaling, which go to the GPU otherwise.
 *
 * DT: compatible "aosp,pl-compositor", reg, interrupts, clocks = pixel clock ("pclk", DP_VIDEO_REF), one port
 * whose endpoint is the DPSUB live video input (port@0). Optional "aosp,lane-order" (0..5, see the RTL OUTPUT
 * register) and "aosp,lsb-align". Optional "aosp,sync-active-high" (2026-12-24): HSYNC and VSYNC to the DPSUB always
 * active high, whatever the mode says. For PL logic that takes its timing from the DPSUB's dp_video_out signals: they
 * repeat the live input's sync levels, while with the DPSUB's own planes they are always active high.
 * Optional "aosp,start-frames" (2026-12-24): empty frames between a mode set and the first picture, for a display that needs
 * some frames to find the first line; it would show a picture sent at once too low for a frame. Default 0.
 * Optional "aosp,sync-frames" (2026-12-25): frames with syncs but without data enable after a mode set, before the start frames.
 * An LVDS panel whose clock was off needs some time with the clock before the first line: else it shows the first
 * frame at a random height, with a bright half line on top (4 frames: 3 of 11 times, 10 frames: never). Default 0.
 *
 * Optional second reg entry (2026-12-30): the PS registers of the port the core reads memory through (AFIFM, S_AXI_HPC1_FPD:
 * 0xfd370000). The driver then gives its reads the highest priority, and the fetch budget is higher (fetch_mbps).
 * Optional "aosp,port-shared-with-rgba2nv12" (2026-12-31): the converter of the recordings reads through the same port (KV260).
 * The higher budget then only applies while nobody has the converter open.
 *
 * Buffer pool (2026-12-25, pool_mb): finding 3 MB of contiguous memory takes the kernel 2-18 ms, because it has to move
 * other pages out of the CMA area, and Android allocates three buffers each time a window is shown. The memory of freed
 * dumb buffers is therefore kept, cleared in the background and given to the next buffer of the same size.
 *
 * Boot picture (2026-12-26): when the boot loader left the compositor running with a picture (logo) in memory that the kernel does
 * not use (reserved, no-map), it is not stopped. If the first mode set asks for the timing that runs already, the core goes on and
 * the first commit replaces the picture at a vertical blanking: a display that takes its signal from the compositor and not from the
 * DPSUB shows no gap, whatever the DPSUB does in between. With another timing the core is stopped and started as always.
 *
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/media-bus-format.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/rgba2nv12.h>
#include <linux/seq_file.h>
#include <linux/shrinker.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_blend.h>
#include <drm/drm_bridge.h>
#include <drm/drm_bridge_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_debugfs.h>
#include <drm/drm_drv.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_plane.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>

#define PLC_ID			0x000
#define PLC_ID_VALUE		0x504c4301
#define PLC_CTRL		0x004
#define PLC_CTRL_ENABLE		BIT(0)
#define PLC_CTRL_VBLANK_IRQ	BIT(1)
#define PLC_CTRL_COMMIT		BIT(2)
#define PLC_CTRL_DONE_IRQ	BIT(3)
#define PLC_STATUS		0x008
#define PLC_STATUS_VBLANK	BIT(0)
#define PLC_STATUS_DONE		BIT(1)
#define PLC_STATUS_UNDERRUN	BIT(2)
#define PLC_STATUS_AXI_ERR	BIT(3)
#define PLC_STATUS_EVENTS	0xf
#define PLC_FRAMES		0x00c
#define PLC_UNDERRUNS		0x010
#define PLC_CONFIG		0x014
#define PLC_CONFIG_SCALER	BIT(8)
#define PLC_H_TIMING		0x020
#define PLC_H_SYNC		0x024
#define PLC_V_TIMING		0x028
#define PLC_V_SYNC		0x02c
#define PLC_OUTPUT		0x030
#define PLC_OUTPUT_HNEG		BIT(0)
#define PLC_OUTPUT_VNEG		BIT(1)
#define PLC_OUTPUT_LSB		BIT(8)
#define PLC_BG_COLOR		0x034
#define PLC_LAYER(n)		(0x100 + (n) * 0x20)
#define PLC_L_CTRL		0x00
#define PLC_L_CTRL_ENABLE	BIT(0)
#define PLC_L_POS		0x04
#define PLC_L_SIZE		0x08
#define PLC_L_STRIDE		0x0c
#define PLC_L_ADDR_LO		0x10
#define PLC_L_ADDR_HI		0x14
#define PLC_L_ADDR1_LO		0x18	/* NV plane 1 (YUV-capable layers) */
#define PLC_L_ADDR1_HI		0x1c
#define PLC_L_CTRL_709		BIT(6)	/* CSC: BT.709 (else BT.601) */
#define PLC_L_CTRL_FULL		BIT(7)	/* CSC: full range (else limited) */
#define PLC_L_CTRL_FMT_HI	BIT(16)	/* FORMAT bit 3 */
#define PLC_L_CTRL_SCALE	BIT(17)	/* scaled, PLC_SCALE() registers (2026-12-25) */
#define PLC_SCALE(n)		(0x200 + (n) * 0x20)
#define PLC_S_SRC		0x00	/* source width, height << 16 */
#define PLC_S_HSTEP		0x04	/* source pixels per output pixel, Q16, 20 bits */
#define PLC_S_VSTEP		0x08
#define PLC_S_HPHASE		0x0c	/* source position of output pixel 0, signed Q16, 21 bits */
#define PLC_S_VPHASE		0x10
#define PLC_MAX_STEP		0xfffff
#define PLC_PHASE_MASK		0x1fffff

#define PLC_MAX_LAYERS		8
#define PLC_MAX_TOTAL		8191	/* 13-bit timing counters */
#define PLC_MIN_VBLANK		3	/* lines: commit window (1 or more) + the 2 lines before the next frame */
#define PLC_MAX_STRIDE		BIT(20)	/* the layer STRIDE register has 20 bits */
#define PLC_MAX_CLOCK_KHZ	300000	/* DPSUB live input limit, and what the design is constrained for */

/*
 * Line fetch bandwidth: the rows of all visible layers of a line must be read within one line time. 128 bits at
 * 333 MHz (zcu104_vcu) is 5333 MB/s raw on HPC1, and the PS DDR has other traffic; a commit above the budget is
 * refused, so drm_hwcomposer composes more layers on the GPU instead of the display tearing.
 * 2026-12-30: 3300 with the port's reads in the DDR controller's low latency class (priority 12-15 of 15). ZCU104, 1920x1080,
 * video recording and four cores writing memory: no underrun in 609 frames, 2983 in 746 frames with priority 0. With 3600 and
 * more, three layers next to a full width scaled one fit the budget but not the line: underruns with one busy core already.
 */
// Off 2026-12-30 (depends on the priority of the port): static unsigned int fetch_mbps = 2400;
#define PLC_FETCH_MBPS		2400
#define PLC_FETCH_MBPS_PRIO	3300
static unsigned int fetch_mbps;
module_param(fetch_mbps, uint, 0644);
MODULE_PARM_DESC(fetch_mbps, "Line fetch budget in MB/s for the atomic check (default 0: 3300 with the read port's priority raised, else 2400)");

#define PLC_AFI_RDQOS		0x08	/* AFIFM RDQoS: priority of the port's reads, used while RDCTRL.FABRIC_QOS_EN is 0 */
#define PLC_AFI_RDQOS_MAX	0xf

static int start_frames = -1;
module_param(start_frames, int, 0644);
MODULE_PARM_DESC(start_frames, "Empty frames between a mode set and the first picture (default -1: from the device tree)");
static int sync_frames = -1;
module_param(sync_frames, int, 0644);
MODULE_PARM_DESC(sync_frames, "Frames without data enable after a mode set (default -1: from the device tree)");

static unsigned int pool_mb = 32;
module_param(pool_mb, uint, 0644);
MODULE_PARM_DESC(pool_mb, "Memory of freed buffers kept for new ones, in MB (default 32, 0: none)");
#define PLC_POOL_MIN		SZ_256K	/* smaller buffers are found quickly */

struct plc_format {
	u32 fourcc;
	u32 code;
};

/* layer FORMAT codes of the RTL (DRM fourcc names, little endian) */
static const struct plc_format plc_formats[] = {
	{ DRM_FORMAT_ABGR8888, 0 },	/* Android RGBA_8888 */
	{ DRM_FORMAT_XBGR8888, 1 },	/* Android RGBX_8888 */
	{ DRM_FORMAT_ARGB8888, 2 },	/* Android BGRA_8888 */
	{ DRM_FORMAT_XRGB8888, 3 },
	{ DRM_FORMAT_RGB565,   4 },	/* Android RGB_565 */
	{ DRM_FORMAT_BGR565,   5 },
	/* YUV, layers < NYUV only (2026-12-19) */
	{ DRM_FORMAT_NV12,     6 },	/* Android YCbCr_420_888 on minigbm, the VCU decoder output */
	{ DRM_FORMAT_NV21,     7 },	/* Android YCrCb_420_SP */
	{ DRM_FORMAT_NV16,     8 },
	{ DRM_FORMAT_NV61,     9 },
	{ DRM_FORMAT_YUYV,    10 },	/* Android YCbCr_422_I */
	{ DRM_FORMAT_YVYU,    11 },
	{ DRM_FORMAT_UYVY,    12 },
	{ DRM_FORMAT_VYUY,    13 },
};
#define PLC_NUM_RGB_FORMATS	6

static bool plc_format_nv(u32 code)
{
	return code >= 6 && code <= 9;
}

static const u64 plc_modifiers[] = {
	DRM_FORMAT_MOD_LINEAR,
	DRM_FORMAT_MOD_INVALID,
};

struct plc_device;

struct plc_bridge {
	struct drm_bridge bridge;
	struct plc_device *plc;
};

/* memory of a freed buffer */
struct plc_pool_mem {
	struct list_head node;
	void *vaddr;
	dma_addr_t dma_addr;
	size_t size;
};

struct plc_pool {
	spinlock_t lock;			/* the lists, bytes and the counters */
	struct list_head clean;			/* zeroed, oldest first */
	struct list_head dirty;			/* to be zeroed by the work */
	size_t bytes;				/* in both lists and in the work */
	unsigned int hits, misses;
	struct work_struct work;
	struct shrinker *shrinker;
};

struct plc_device {
	struct drm_device drm;
	struct device *dev;
	void __iomem *regs;
	void __iomem *afi;			/* registers of the PS port the core reads through, or NULL */
	bool port_shared;			/* DT: rgba2nv12 reads through the same port */
	struct clk *pclk;
	bool pclk_on;
	unsigned int num_layers;
	unsigned int num_yuv;			/* layers 0 .. num_yuv-1 take YUV formats (CONFIG.NYUV) */
	unsigned int max_width;			/* line buffer pixels at 32 bpp */
	bool scaler;				/* CONFIG: planes can be scaled */
	bool sync_active_high;			/* DT: never invert the syncs */
	u32 start_frames;			/* DT: empty frames before the first picture */
	u32 sync_frames;			/* DT: frames without data enable before them */
	u32 output;				/* OUTPUT lane order / alignment from the DT */
	bool boot_picture;			/* the boot loader's picture is still on */
	u32 boot_frames;			/* FRAMES at boot_time, to measure its pixel clock */
	ktime_t boot_time;
	bool no_restart;			/* this mode set took over the running core */

	spinlock_t ctrl_lock;			/* ctrl */
	u32 ctrl;				/* CTRL without COMMIT */
	struct drm_pending_vblank_event *event;	/* under drm.event_lock */
	atomic_t axi_errors;			/* interrupts with STATUS.AXI_ERROR */

	struct plc_pool pool;

	struct drm_plane planes[PLC_MAX_LAYERS];
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct plc_bridge *fmt_bridge;
	struct drm_bridge *next_bridge;
};

static inline struct plc_device *to_plc(struct drm_device *drm)
{
	return container_of(drm, struct plc_device, drm);
}

static inline void plc_write(struct plc_device *plc, u32 reg, u32 val)
{
	writel(val, plc->regs + reg);
}

static inline u32 plc_read(struct plc_device *plc, u32 reg)
{
	return readl(plc->regs + reg);
}

static void plc_set_ctrl(struct plc_device *plc, u32 set, u32 clear, bool commit)
{
	unsigned long flags;

	spin_lock_irqsave(&plc->ctrl_lock, flags);
	plc->ctrl = (plc->ctrl & ~clear) | set;
	plc_write(plc, PLC_CTRL, plc->ctrl | (commit ? PLC_CTRL_COMMIT : 0));
	spin_unlock_irqrestore(&plc->ctrl_lock, flags);
}

/* Reads of the display first: a line that comes late is a glitch on the screen, everybody else only waits */
static void plc_raise_priority(struct plc_device *plc)
{
	if (plc->afi)
		writel(PLC_AFI_RDQOS_MAX, plc->afi + PLC_AFI_RDQOS);
}

static unsigned int plc_fetch_mbps(struct plc_device *plc)
{
	unsigned int mbps = READ_ONCE(fetch_mbps);

	// Off 2026-12-31 (shared port): return mbps ? mbps : plc->afi ? PLC_FETCH_MBPS_PRIO : PLC_FETCH_MBPS;
	if (mbps)
		return mbps;
	/*
	 * The priority helps against the other ports, not against the converter on the same one: it takes up to half of the
	 * port. KV260, 1920x1080, recording while apps open and close: 0 underruns in 1660 frames with 2400, 47 in 1578
	 * with 2700, 68 in 1725 with 3300.
	 */
	if (!plc->afi || (plc->port_shared && rgba2nv12_active()))
		return PLC_FETCH_MBPS;
	return PLC_FETCH_MBPS_PRIO;
}

/* ---------------------------------------------------------------------------------------------- planes */

static unsigned int plc_layer_index(struct drm_plane *plane)
{
	struct plc_device *plc = to_plc(plane->dev);

	return plane - plc->planes;
}

static int plc_format_code(u32 fourcc)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(plc_formats); i++)
		if (plc_formats[i].fourcc == fourcc)
			return plc_formats[i].code;
	return -EINVAL;
}

/* the part of the framebuffer a plane reads, and how it is scaled to ps->dst */
struct plc_src {
	u32 x, y, w, h;
	bool scaled;
	u32 hstep, vstep;		/* Q16 */
	s32 hphase, vphase;
};

static void plc_get_src(const struct drm_plane_state *ps, struct plc_src *s)
{
	const struct drm_format_info *f = ps->fb->format;
	u32 dw = drm_rect_width(&ps->dst), dh = drm_rect_height(&ps->dst);
	u32 sw = drm_rect_width(&ps->src), sh = drm_rect_height(&ps->src);

	memset(s, 0, sizeof(*s));
	s->x = ps->src.x1 >> 16;
	s->y = ps->src.y1 >> 16;
	s->w = dw;
	s->h = dh;
	if (!to_plc(ps->plane->dev)->scaler ||
	    (sw == dw << 16 && sh == dh << 16 && !((ps->src.x1 | ps->src.y1) & 0xffff)))
		return;

	/* whole pixels around the rectangle, from the start of a chroma pair (4:2:0: of a line pair) */
	s->scaled = true;
	s->x = rounddown(s->x, f->hsub);
	s->y = rounddown(s->y, f->vsub);
	s->w = DIV_ROUND_UP(ps->src.x2, 1 << 16) - s->x;
	s->h = DIV_ROUND_UP(ps->src.y2, 1 << 16) - s->y;
	/* centre of output pixel 0 in source pixels, whose centres are the integers */
	s->hstep = sw / dw;
	s->vstep = sh / dh;
	s->hphase = (s32)(s->hstep / 2) - 0x8000 + (ps->src.x1 - (s32)(s->x << 16));
	s->vphase = (s32)(s->vstep / 2) - 0x8000 + (ps->src.y1 - (s32)(s->y << 16));
}

/*
 * Address of the first visible pixel: from the clipped source rectangle (ps->src, which goes with ps->dst), not
 * drm_fb_dma_get_gem_addr(): that one takes the unclipped src_x/src_y, so a plane partly off the left or top edge
 * (negative crtc_x/crtc_y) showed its buffer shifted instead of cropped.
 */
static dma_addr_t plc_fb_addr(const struct drm_plane_state *ps, const struct plc_src *s)
{
	const struct drm_framebuffer *fb = ps->fb;

	return drm_fb_dma_get_gem_obj(ps->fb, 0)->dma_addr + fb->offsets[0] +
	       (dma_addr_t)s->y * fb->pitches[0] + s->x * fb->format->cpp[0];
}

/* NV plane 1 (chroma) at the first visible pixel: subsampled source position */
static dma_addr_t plc_fb_addr1(const struct drm_plane_state *ps, const struct plc_src *s)
{
	const struct drm_framebuffer *fb = ps->fb;
	const struct drm_format_info *f = fb->format;

	return drm_fb_dma_get_gem_obj(ps->fb, 1)->dma_addr + fb->offsets[1] +
	       (dma_addr_t)(s->y / f->vsub) * fb->pitches[1] + (s->x / f->hsub) * f->cpp[1];
}

/*
 * Line buffer pixels a row takes (from its first 16-byte word), and what fetching it costs in bytes of the read
 * port: YUV rows hold R while they are converted (NV: 4 clocks per 16-pixel Y beat, packed: 2 per 8 pixels), so
 * they count as 4x / 2x their Y / packed bytes, plus the NV chroma row.
 * 2026-12-21: the core unpacks every format before the line buffers (32 bits per pixel there), so RGB565 / BGR565
 * rows also hold R for 2 clocks per 8-pixel beat and count as 2x their bytes; their line buffer pixels were
 * already counted as 32-bit ones.
 * 2026-12-25, a scaled plane: two source rows, and the scaler's clocks: one per output pixel and about 128 to start (the
 * port is idle then, or reads other rows). A clock counts as 8 bytes, what the default budget moves in one at 300 MHz;
 * so does the conversion of these rows (a clock per 4 pixels), not as the 16 bytes above.
 */
static void plc_row_cost(const struct drm_plane_state *ps, const struct plc_src *s, u32 *pixels, u64 *bytes)
{
	const struct drm_format_info *f = ps->fb->format;
	u32 start = plc_fb_addr(ps, s) & 15;
	u32 w = s->w;
	int code = plc_format_code(f->format);

	if (s->scaled) {
		u32 row = ALIGN(start + w * f->cpp[0], 16);

		*pixels = start / f->cpp[0] + w;
		if (plc_format_nv(code))		/* Y conversion 2 bytes per pixel, chroma row */
			row *= 3;
		*bytes = 2 * row + 8 * (drm_rect_width(&ps->dst) + 128);
	} else if (plc_format_nv(code)) {
		*pixels = start + w;
		*bytes = 4 * ALIGN(start + w, 16) + ALIGN(start + w, 16);
	} else if (code >= 10) {
		*pixels = start / 2 + w;
		*bytes = 2 * ALIGN(start + 2 * w, 16);
	} else if (f->cpp[0] == 2) {		/* 2026-12-21: RGB565, BGR565 */
		*pixels = start / 2 + w;
		*bytes = 2 * ALIGN(start + 2 * w, 16);
	} else {
		*pixels = (start + w * f->cpp[0]) / f->cpp[0];
		*bytes = ALIGN(start + w * f->cpp[0], 16);
	}
}

static int plc_plane_atomic_check(struct drm_plane *plane, struct drm_atomic_state *state)
{
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(state, plane);
	struct plc_device *plc = to_plc(plane->dev);
	struct drm_crtc_state *cs;
	struct drm_framebuffer *fb = ps->fb;
	//unsigned int cpp, w;		// Off 2026-12-19: w only in plc_row_cost
	unsigned int cpp;
	struct plc_src s;
	dma_addr_t addr;
	int ret, code;
	u32 pixels;
	u64 bytes;

	if (!ps->crtc || !fb)
		return 0;

	cs = drm_atomic_get_new_crtc_state(state, ps->crtc);
	ret = drm_atomic_helper_check_plane_state(ps, cs, plc->scaler ? 1 : DRM_PLANE_NO_SCALING,
						  plc->scaler ? PLC_MAX_STEP : DRM_PLANE_NO_SCALING, true, true);
	if (ret)
		return ret;
	if (!ps->visible)
		return 0;
	plc_get_src(ps, &s);

	// Off 2026-12-19 (YUV formats: own alignment rules, line buffer pixels from plc_row_cost):
	//if (plc_format_code(fb->format->format) < 0)
	//	return -EINVAL;
	//cpp = fb->format->cpp[0];
	//if (fb->pitches[0] % 16 || fb->pitches[0] >= PLC_MAX_STRIDE)
	//	return -EINVAL;
	//
	///* the row (from its first 16-byte word) must fit a line buffer bank */
	//addr = plc_fb_addr(ps);
	//w = drm_rect_width(&ps->dst);
	//if (addr % cpp || (addr & 15) + w * cpp > plc->max_width * 4)
	//	return -EINVAL;
	code = plc_format_code(fb->format->format);
	if (code < 0)
		return -EINVAL;
	if (code >= PLC_NUM_RGB_FORMATS && plc_layer_index(plane) >= plc->num_yuv)
		return -EINVAL;
	cpp = fb->format->cpp[0];
	if (fb->pitches[0] % 16 || fb->pitches[0] >= PLC_MAX_STRIDE)
		return -EINVAL;

	addr = plc_fb_addr(ps, &s);
	if (addr % cpp)
		return -EINVAL;
	if (code >= PLC_NUM_RGB_FORMATS) {
		/* pixel pairs share chroma: even source x (4-byte aligned packed rows) */
		if (s.x & 1 || addr & 1 || (code >= 10 && addr & 3))
			return -EINVAL;
		if (plc_format_nv(code)) {
			/* one pitch for both planes, the same offset in 16 bytes; 4:2:0 from an even line */
			if (fb->pitches[1] != fb->pitches[0] || (plc_fb_addr1(ps, &s) & 15) != (addr & 15))
				return -EINVAL;
			if (fb->format->vsub == 2 && s.y & 1)
				return -EINVAL;
		}
	}

	/* the row (from its first 16-byte word) must fit a line buffer bank */
	plc_row_cost(ps, &s, &pixels, &bytes);
	if (pixels > plc->max_width)
		return -EINVAL;

	return 0;
}

static void plc_plane_atomic_update(struct drm_plane *plane, struct drm_atomic_state *state)
{
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(state, plane);
	struct plc_device *plc = to_plc(plane->dev);
	u32 base = PLC_LAYER(plc_layer_index(plane));
	struct drm_framebuffer *fb = ps->fb;
	u32 blend, ctrl;
	struct plc_src s;
	dma_addr_t addr;
	int code;

	if (!ps->visible || !fb) {
		plc_write(plc, base + PLC_L_CTRL, 0xff00);
		return;
	}

	switch (ps->pixel_blend_mode) {
	case DRM_MODE_BLEND_PIXEL_NONE:
		blend = 0;
		break;
	case DRM_MODE_BLEND_COVERAGE:
		blend = 2;
		break;
	default:
		blend = 1;
		break;
	}

	plc_get_src(ps, &s);
	addr = plc_fb_addr(ps, &s);
	plc_write(plc, base + PLC_L_POS, ps->dst.x1 | (ps->dst.y1 << 16));
	plc_write(plc, base + PLC_L_SIZE, drm_rect_width(&ps->dst) | (drm_rect_height(&ps->dst) << 16));
	plc_write(plc, base + PLC_L_STRIDE, fb->pitches[0]);
	plc_write(plc, base + PLC_L_ADDR_LO, lower_32_bits(addr));
	plc_write(plc, base + PLC_L_ADDR_HI, upper_32_bits(addr));
	// Off 2026-12-19 (FORMAT bit 3, CSC, plane 1):
	//ctrl = PLC_L_CTRL_ENABLE | (plc_format_code(fb->format->format) << 1) | (blend << 4) |
	//       ((ps->alpha >> 8) << 8);
	code = plc_format_code(fb->format->format);
	ctrl = PLC_L_CTRL_ENABLE | ((code & 7) << 1) | (blend << 4) | ((ps->alpha >> 8) << 8);
	if (code & 8)
		ctrl |= PLC_L_CTRL_FMT_HI;
	if (code >= PLC_NUM_RGB_FORMATS) {
		if (ps->color_encoding == DRM_COLOR_YCBCR_BT709)
			ctrl |= PLC_L_CTRL_709;
		if (ps->color_range == DRM_COLOR_YCBCR_FULL_RANGE)
			ctrl |= PLC_L_CTRL_FULL;
	}
	if (plc_format_nv(code)) {
		dma_addr_t addr1 = plc_fb_addr1(ps, &s);

		plc_write(plc, base + PLC_L_ADDR1_LO, lower_32_bits(addr1));
		plc_write(plc, base + PLC_L_ADDR1_HI, upper_32_bits(addr1));
	}
	if (s.scaled) {
		u32 sc = PLC_SCALE(plc_layer_index(plane));

		plc_write(plc, sc + PLC_S_SRC, s.w | (s.h << 16));
		plc_write(plc, sc + PLC_S_HSTEP, s.hstep);
		plc_write(plc, sc + PLC_S_VSTEP, s.vstep);
		plc_write(plc, sc + PLC_S_HPHASE, s.hphase & PLC_PHASE_MASK);
		plc_write(plc, sc + PLC_S_VPHASE, s.vphase & PLC_PHASE_MASK);
		ctrl |= PLC_L_CTRL_SCALE;
	}
	plc_write(plc, base + PLC_L_CTRL, ctrl);
}

static void plc_plane_atomic_disable(struct drm_plane *plane, struct drm_atomic_state *state)
{
	struct plc_device *plc = to_plc(plane->dev);

	plc_write(plc, PLC_LAYER(plc_layer_index(plane)) + PLC_L_CTRL, 0xff00);
}

static const struct drm_plane_helper_funcs plc_plane_helper_funcs = {
	.atomic_check	= plc_plane_atomic_check,
	.atomic_update	= plc_plane_atomic_update,
	.atomic_disable	= plc_plane_atomic_disable,
};

static const struct drm_plane_funcs plc_plane_funcs = {
	.update_plane		= drm_atomic_helper_update_plane,
	.disable_plane		= drm_atomic_helper_disable_plane,
	.destroy		= drm_plane_cleanup,
	.reset			= drm_atomic_helper_plane_reset,
	.atomic_duplicate_state	= drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state	= drm_atomic_helper_plane_destroy_state,
};

static int plc_create_planes(struct plc_device *plc)
{
	u32 formats[ARRAY_SIZE(plc_formats)];
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(plc_formats); i++)
		formats[i] = plc_formats[i].fourcc;

	for (i = 0; i < plc->num_layers; i++) {
		struct drm_plane *plane = &plc->planes[i];
		bool yuv = i < plc->num_yuv;

		// Off 2026-12-19: the YUV formats on the YUV-capable layers only
		//ret = drm_universal_plane_init(&plc->drm, plane, 1, &plc_plane_funcs, formats,
		//			       ARRAY_SIZE(formats), plc_modifiers,
		//			       i == 0 ? DRM_PLANE_TYPE_PRIMARY : DRM_PLANE_TYPE_OVERLAY, NULL);
		ret = drm_universal_plane_init(&plc->drm, plane, 1, &plc_plane_funcs, formats,
					       yuv ? ARRAY_SIZE(formats) : PLC_NUM_RGB_FORMATS, plc_modifiers,
					       i == 0 ? DRM_PLANE_TYPE_PRIMARY : DRM_PLANE_TYPE_OVERLAY, NULL);
		if (ret)
			return ret;
		if (yuv) {
			ret = drm_plane_create_color_properties(plane,
								BIT(DRM_COLOR_YCBCR_BT601) |
								BIT(DRM_COLOR_YCBCR_BT709),
								BIT(DRM_COLOR_YCBCR_LIMITED_RANGE) |
								BIT(DRM_COLOR_YCBCR_FULL_RANGE),
								DRM_COLOR_YCBCR_BT601,
								DRM_COLOR_YCBCR_LIMITED_RANGE);
			if (ret)
				return ret;
		}
		if (plc->scaler) {
			ret = drm_plane_create_scaling_filter_property(plane, BIT(DRM_SCALING_FILTER_DEFAULT));
			if (ret)
				return ret;
		}
		drm_plane_helper_add(plane, &plc_plane_helper_funcs);
		drm_plane_create_zpos_immutable_property(plane, i);
		drm_plane_create_alpha_property(plane);
		drm_plane_create_blend_mode_property(plane, BIT(DRM_MODE_BLEND_PIXEL_NONE) |
							    BIT(DRM_MODE_BLEND_PREMULTI) |
							    BIT(DRM_MODE_BLEND_COVERAGE));
	}
	return 0;
}

/* ---------------------------------------------------------------------------------------------- CRTC */

static enum drm_mode_status plc_crtc_mode_valid(struct drm_crtc *crtc, const struct drm_display_mode *mode)
{
	struct plc_device *plc = to_plc(crtc->dev);

	if (mode->flags & DRM_MODE_FLAG_INTERLACE)
		return MODE_NO_INTERLACE;
	if (mode->hdisplay > plc->max_width)
		return MODE_BAD_HVALUE;
	if (mode->htotal > PLC_MAX_TOTAL || mode->vtotal > PLC_MAX_TOTAL)
		return MODE_BAD;
	if (mode->clock > PLC_MAX_CLOCK_KHZ)
		return MODE_CLOCK_HIGH;
	/*
	 * 2026-12-21: the core sets and clears VSYNC at the HSYNC leading edge of VSYNC's first line and of the
	 * line after its last one, so both pulses must exist and start inside their totals (a VSYNC that ends
	 * with the frame is programmed as ending at line 0, plc_crtc_atomic_enable). It takes a commit in the
	 * vertical blanking before its last two lines (PLC_MIN_VBLANK): with less, no page flip would complete.
	 */
	if (mode->hsync_start >= mode->htotal || mode->hsync_end <= mode->hsync_start)
		return MODE_HSYNC;
	if (mode->vsync_start >= mode->vtotal || mode->vsync_end <= mode->vsync_start)
		return MODE_VSYNC;
	if (mode->vtotal - mode->vdisplay < PLC_MIN_VBLANK)
		return MODE_VBLANK_NARROW;
	return MODE_OK;
}

static int plc_crtc_atomic_check(struct drm_crtc *crtc, struct drm_atomic_state *state)
{
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(state, crtc);
	const struct drm_display_mode *m = &cs->adjusted_mode;
	const struct drm_plane_state *ps;
	struct drm_plane *plane;
	// Off 2026-12-30 (the sum of all planes, also of those that never share a line): u64 bytes = 0, budget;
	u64 cost[PLC_MAX_LAYERS], bytes = 0, budget;
	int y1[PLC_MAX_LAYERS], y2[PLC_MAX_LAYERS], n = 0, i, j;

	if (!cs->active || !m->clock)
		return 0;

	/* bytes per line as fetched: from the first 16-byte word of each row, whole words */
	drm_atomic_crtc_state_for_each_plane_state(plane, ps, cs) {
		if (!ps->visible || !ps->fb)
			continue;
		// Off 2026-12-19 (YUV rows: chroma row + conversion time, plc_row_cost):
		///* row start within its 16-byte word (pitches are multiples of 16, so the first row's) */
		//u32 cpp = ps->fb->format->cpp[0];
		//u32 start = plc_fb_addr(ps) & 15;
		//
		//bytes += ALIGN(start + drm_rect_width(&ps->dst) * cpp, 16);
		struct plc_src s;
		u32 pixels;
		u64 b;

		plc_get_src(ps, &s);
		plc_row_cost(ps, &s, &pixels, &b);
		// Off 2026-12-30: bytes += b;
		if (WARN_ON_ONCE(n == PLC_MAX_LAYERS))
			return -EINVAL;
		cost[n] = b;
		y1[n] = ps->dst.y1;
		y2[n++] = ps->dst.y2;
	}
	/*
	 * 2026-12-30: the most expensive line counts, not all planes together: status bar and taskbar are at opposite ends
	 * of the screen. The planes of a line only grow at a plane's first line, so these are the lines to look at.
	 */
	for (i = 0; i < n; i++) {
		u64 line = 0;

		for (j = 0; j < n; j++)
			if (y1[j] <= y1[i] && y1[i] < y2[j])
				line += cost[j];
		bytes = max(bytes, line);
	}
	budget = div_u64((u64)plc_fetch_mbps(to_plc(crtc->dev)) * 1000 * m->htotal, m->clock);
	if (bytes > budget) {
		drm_dbg_kms(crtc->dev, "%llu bytes per line, %llu fit in a line time\n", bytes, budget);
		return -EINVAL;
	}
	return 0;
}

static void plc_send_pending_event(struct plc_device *plc)
{
	struct drm_crtc *crtc = &plc->crtc;
	unsigned long flags;

	spin_lock_irqsave(&plc->drm.event_lock, flags);
	if (plc->event) {
		drm_crtc_send_vblank_event(crtc, plc->event);
		plc->event = NULL;
		drm_crtc_vblank_put(crtc);
	}
	spin_unlock_irqrestore(&plc->drm.event_lock, flags);
}

static u32 plc_sync_frames(struct plc_device *plc)
{
	return sync_frames >= 0 ? min(sync_frames, 60) : min(plc->sync_frames, 60U);
}

/* The core runs with a picture from memory that the kernel does not use: left by the boot loader. */
static bool plc_boot_picture_on(struct plc_device *plc)
{
	unsigned int i, layers = 0;

	if (!(plc_read(plc, PLC_CTRL) & PLC_CTRL_ENABLE))
		return false;
	for (i = 0; i < plc->num_layers; i++) {
		u32 ctrl = plc_read(plc, PLC_LAYER(i) + PLC_L_CTRL);
		u64 addr = (u64)plc_read(plc, PLC_LAYER(i) + PLC_L_ADDR_HI) << 32 |
			   plc_read(plc, PLC_LAYER(i) + PLC_L_ADDR_LO);

		if (!(ctrl & PLC_L_CTRL_ENABLE))
			continue;
		/* RGB only: one address */
		if (ctrl & PLC_L_CTRL_FMT_HI || ((ctrl >> 1) & 7) >= PLC_NUM_RGB_FORMATS || !addr ||
		    region_intersects(addr, 1, IORESOURCE_SYSTEM_RAM, IORES_DESC_NONE) != REGION_DISJOINT)
			return false;
		layers++;
	}
	return layers;
}

/* The first mode set after the boot picture: true if the core can go on as it is, with the layers of the first commit. */
static bool plc_take_over(struct plc_device *plc, const struct drm_display_mode *m, u32 out)
{
	const struct {
		u32 reg, val;
	} t[] = {
		{ PLC_H_TIMING, m->hdisplay | (m->htotal << 16) },
		{ PLC_H_SYNC, m->hsync_start | (m->hsync_end << 16) },
		{ PLC_V_TIMING, m->vdisplay | (m->vtotal << 16) },
		{ PLC_V_SYNC, m->vsync_start | ((m->vsync_end % m->vtotal) << 16) },
		{ PLC_OUTPUT, out },
	};
	u32 frames, want;
	unsigned int i;

	if (!plc->boot_picture)
		return false;
	plc->boot_picture = false;
	if (!plc->pclk_on)
		return false;

	for (i = 0; i < ARRAY_SIZE(t); i++) {
		u32 v = plc_read(plc, t[i].reg);

		if (v != t[i].val) {
			drm_info(&plc->drm, "boot picture: register %03x is %08x, not %08x: restart\n", t[i].reg, v, t[i].val);
			return false;
		}
	}
	/*
	 * The pixel clock from the frames since the probe, 1 % accuracy: the clock driver does not know the fractional part of a PLL
	 * that the boot loader has set in the hardware, and clk_get_rate() is wrong then.
	 */
	frames = plc_read(plc, PLC_FRAMES) - plc->boot_frames;
	want = div_u64(div_u64((u64)ktime_us_delta(ktime_get(), plc->boot_time) * m->clock, m->htotal * m->vtotal), 1000);
	if (abs((int)(frames - want)) > want / 100 + 2) {
		drm_info(&plc->drm, "boot picture: %u frames, %u expected: another pixel clock, restart\n", frames, want);
		return false;
	}
	/* not committed here: they go off together with the first commit */
	for (i = 0; i < plc->num_layers; i++)
		plc_write(plc, PLC_LAYER(i) + PLC_L_CTRL, 0xff00);
	drm_info(&plc->drm, "boot picture: taken over without a restart (%u frames, %u expected, clock driver says %lu Hz)\n",
		 frames, want, clk_get_rate(plc->pclk));
	return true;
}

static void plc_crtc_atomic_enable(struct drm_crtc *crtc, struct drm_atomic_state *state)
{
	struct plc_device *plc = to_plc(crtc->dev);
	struct drm_display_mode *m = &crtc->state->adjusted_mode;
	u32 out = plc->output;
	int ret;

	plc_raise_priority(plc);	/* again after a suspend that switched the PS registers off */

	if (m->flags & DRM_MODE_FLAG_NHSYNC && !plc->sync_active_high)
		out |= PLC_OUTPUT_HNEG;
	if (m->flags & DRM_MODE_FLAG_NVSYNC && !plc->sync_active_high)
		out |= PLC_OUTPUT_VNEG;

	plc->no_restart = plc_take_over(plc, m, out);
	if (plc->no_restart) {
		plc_write(plc, PLC_STATUS, PLC_STATUS_EVENTS);
		plc_set_ctrl(plc, PLC_CTRL_ENABLE | PLC_CTRL_DONE_IRQ, 0, false);
		drm_crtc_vblank_on(crtc);
		return;
	}

	/* the pixel side takes the timing registers only while stopped */
	plc_set_ctrl(plc, 0, PLC_CTRL_ENABLE | PLC_CTRL_DONE_IRQ, false);

	/* still on from a boot picture: the rate can only be changed while it is off */
	if (plc->pclk_on) {
		clk_disable_unprepare(plc->pclk);
		plc->pclk_on = false;
	}
	ret = clk_set_rate(plc->pclk, m->clock * 1000UL);
	if (ret)
		drm_warn(&plc->drm, "pixel clock %d kHz: %d\n", m->clock, ret);
	else if (abs((long)clk_get_rate(plc->pclk) - (long)m->clock * 1000) > m->clock * 5)
		drm_warn(&plc->drm, "pixel clock %lu Hz for %d kHz\n", clk_get_rate(plc->pclk), m->clock);
	if (!plc->pclk_on && !clk_prepare_enable(plc->pclk))
		plc->pclk_on = true;
	udelay(10);

	plc_write(plc, PLC_H_TIMING, m->hdisplay | (m->htotal << 16));
	plc_write(plc, PLC_H_SYNC, m->hsync_start | (m->hsync_end << 16));
	/* sync frames: no active lines, so no data enable, until plc_end_sync_frames() */
	plc_write(plc, PLC_V_TIMING, (plc_sync_frames(plc) ? 0 : m->vdisplay) | (m->vtotal << 16));
	// Off 2026-12-21 (vsync_end == vtotal: the line counter never gets there, VSYNC stayed on for good):
	//plc_write(plc, PLC_V_SYNC, m->vsync_start | (m->vsync_end << 16));
	plc_write(plc, PLC_V_SYNC, m->vsync_start | ((m->vsync_end % m->vtotal) << 16));
	plc_write(plc, PLC_OUTPUT, out);
	plc_write(plc, PLC_BG_COLOR, 0);
	plc_write(plc, PLC_STATUS, PLC_STATUS_EVENTS);

	plc_set_ctrl(plc, PLC_CTRL_ENABLE | PLC_CTRL_DONE_IRQ, 0, false);
	drm_crtc_vblank_on(crtc);
}

/*
 * "aosp,sync-frames" are over. The core takes the timing registers only while stopped, and starts in the last line of a
 * frame: restarted in line 0 (the vertical blanking interrupt of a frame without active lines) the syncs go on without
 * a gap.
 */
static void plc_end_sync_frames(struct plc_device *plc, struct drm_crtc *crtc)
{
	struct drm_display_mode *m = &crtc->state->adjusted_mode;

	plc_set_ctrl(plc, 0, PLC_CTRL_ENABLE, false);
	plc_write(plc, PLC_V_TIMING, m->vdisplay | (m->vtotal << 16));
	plc_read(plc, PLC_CTRL);
	udelay(1);
	plc_set_ctrl(plc, PLC_CTRL_ENABLE, 0, false);
}

static void plc_crtc_atomic_disable(struct drm_crtc *crtc, struct drm_atomic_state *state)
{
	struct plc_device *plc = to_plc(crtc->dev);
	unsigned long flags;
	unsigned int i;

	drm_crtc_vblank_off(crtc);
	plc_set_ctrl(plc, 0, PLC_CTRL_ENABLE | PLC_CTRL_DONE_IRQ | PLC_CTRL_VBLANK_IRQ, false);
	/*
	 * All layers off in the hardware, shadow and active set (a COMMIT latches at once while the core is stopped).
	 * Planes of an inactive CRTC get no atomic_disable (commit_tail_rpm), so a plane detached with or after this
	 * disable would stay enabled in the core with its old, by then freed, buffer; and the active set would show
	 * the old layers for the first frame after the next enable. The enable commit programs all attached planes
	 * again.
	 */
	for (i = 0; i < plc->num_layers; i++)
		plc_write(plc, PLC_LAYER(i) + PLC_L_CTRL, 0xff00);
	plc_set_ctrl(plc, 0, 0, true);
	if (plc->pclk_on) {
		clk_disable_unprepare(plc->pclk);
		plc->pclk_on = false;
	}

	/* a commit the stopped core will not report any more, and this commit's own event */
	plc_send_pending_event(plc);
	spin_lock_irqsave(&crtc->dev->event_lock, flags);
	if (crtc->state->event) {
		drm_crtc_send_vblank_event(crtc, crtc->state->event);
		crtc->state->event = NULL;
	}
	spin_unlock_irqrestore(&crtc->dev->event_lock, flags);
}

static void plc_crtc_atomic_flush(struct drm_crtc *crtc, struct drm_atomic_state *state)
{
	struct plc_device *plc = to_plc(crtc->dev);
	struct drm_pending_vblank_event *event = crtc->state->event;
	unsigned long flags;

	if (event) {
		crtc->state->event = NULL;
		WARN_ON(drm_crtc_vblank_get(crtc) != 0);
		spin_lock_irqsave(&crtc->dev->event_lock, flags);
		WARN_ON(plc->event);
		plc->event = event;
		spin_unlock_irqrestore(&crtc->dev->event_lock, flags);
	}
	/* latched at the next vertical blanking, COMMIT_DONE then sends the event */
	plc_set_ctrl(plc, 0, 0, true);
}

static int plc_crtc_enable_vblank(struct drm_crtc *crtc)
{
	struct plc_device *plc = to_plc(crtc->dev);

	/* STATUS.VBLANK is set every frame, also while its interrupt is off: without this a stale one fires at once */
	plc_write(plc, PLC_STATUS, PLC_STATUS_VBLANK);
	plc_set_ctrl(plc, PLC_CTRL_VBLANK_IRQ, 0, false);
	return 0;
}

static void plc_crtc_disable_vblank(struct drm_crtc *crtc)
{
	plc_set_ctrl(to_plc(crtc->dev), 0, PLC_CTRL_VBLANK_IRQ, false);
}

static const struct drm_crtc_helper_funcs plc_crtc_helper_funcs = {
	.mode_valid	= plc_crtc_mode_valid,
	.atomic_check	= plc_crtc_atomic_check,
	.atomic_enable	= plc_crtc_atomic_enable,
	.atomic_disable	= plc_crtc_atomic_disable,
	.atomic_flush	= plc_crtc_atomic_flush,
};

static const struct drm_crtc_funcs plc_crtc_funcs = {
	.set_config		= drm_atomic_helper_set_config,
	.page_flip		= drm_atomic_helper_page_flip,
	.destroy		= drm_crtc_cleanup,
	.reset			= drm_atomic_helper_crtc_reset,
	.atomic_duplicate_state	= drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state	= drm_atomic_helper_crtc_destroy_state,
	.enable_vblank		= plc_crtc_enable_vblank,
	.disable_vblank		= plc_crtc_disable_vblank,
};

static irqreturn_t plc_irq(int irq, void *arg)
{
	struct plc_device *plc = arg;
	u32 st = plc_read(plc, PLC_STATUS) & PLC_STATUS_EVENTS;

	if (!st)
		return IRQ_NONE;
	plc_write(plc, PLC_STATUS, st);

	if (st & PLC_STATUS_VBLANK)
		drm_crtc_handle_vblank(&plc->crtc);
	if (st & PLC_STATUS_DONE)
		plc_send_pending_event(plc);
	if (st & PLC_STATUS_UNDERRUN)
		dev_dbg_ratelimited(plc->dev, "line fetch underrun (%u in total)\n",
				    plc_read(plc, PLC_UNDERRUNS));
	if (st & PLC_STATUS_AXI_ERR) {
		atomic_inc(&plc->axi_errors);
		dev_err_ratelimited(plc->dev, "AXI read error\n");
	}
	return IRQ_HANDLED;
}

/*
 * <debugfs>/dri/<n>/plc_status: the core's counters. Underruns and AXI errors have no interrupt of their own (they are
 * seen with the next vblank / commit interrupt, and none comes while both are off); the hardware counts every underrun.
 */
static int plc_status_show(struct seq_file *m, void *data)
{
	struct drm_debugfs_entry *entry = m->private;
	struct plc_device *plc = to_plc(entry->dev);
	u32 ctrl = plc_read(plc, PLC_CTRL), st = plc_read(plc, PLC_STATUS);

	seq_printf(m, "ctrl 0x%x%s, status 0x%03x%s%s\n", ctrl, ctrl & PLC_CTRL_ENABLE ? " (running)" : " (stopped)",
		   st, st & PLC_STATUS_UNDERRUN ? " underrun" : "", st & PLC_STATUS_AXI_ERR ? " axi-error" : "");
	seq_printf(m, "frames %u\nunderruns %u\naxi_error_interrupts %d\n", plc_read(plc, PLC_FRAMES),
		   plc_read(plc, PLC_UNDERRUNS), atomic_read(&plc->axi_errors));
	seq_printf(m, "fetch_mbps %u\nread_priority %d\n", plc_fetch_mbps(plc),
		   plc->afi ? (int)(readl(plc->afi + PLC_AFI_RDQOS) & 0xf) : -1);
	seq_printf(m, "pool_kb %zu\npool_hits %u\npool_misses %u\n", READ_ONCE(plc->pool.bytes) >> 10,
		   READ_ONCE(plc->pool.hits), READ_ONCE(plc->pool.misses));
	return 0;
}

/* ---------------------------------------------------------------------------------------------- bridge */

static int plc_bridge_attach(struct drm_bridge *bridge, struct drm_encoder *encoder,
			     enum drm_bridge_attach_flags flags)
{
	struct plc_bridge *pb = container_of(bridge, struct plc_bridge, bridge);

	return drm_bridge_attach(encoder, pb->plc->next_bridge, bridge, flags);
}

/* RGB888 only: the compositor output, 8 bits per component */
static u32 *plc_bridge_get_input_bus_fmts(struct drm_bridge *bridge, struct drm_bridge_state *bridge_state,
					  struct drm_crtc_state *crtc_state,
					  struct drm_connector_state *conn_state, u32 output_fmt,
					  unsigned int *num_input_fmts)
{
	u32 *fmts;

	*num_input_fmts = 0;
	if (output_fmt != MEDIA_BUS_FMT_RGB888_1X24)
		return NULL;
	fmts = kmalloc(sizeof(*fmts), GFP_KERNEL);
	if (!fmts)
		return NULL;
	fmts[0] = MEDIA_BUS_FMT_RGB888_1X24;
	*num_input_fmts = 1;
	return fmts;
}

static const struct drm_bridge_funcs plc_bridge_funcs = {
	.attach				= plc_bridge_attach,
	.atomic_get_input_bus_fmts	= plc_bridge_get_input_bus_fmts,
	.atomic_duplicate_state		= drm_atomic_helper_bridge_duplicate_state,
	.atomic_destroy_state		= drm_atomic_helper_bridge_destroy_state,
	.atomic_reset			= drm_atomic_helper_bridge_reset,
};

/* ----------------------------------------------------------------------------------------- buffer memory */

static void plc_pool_clear(struct plc_pool_mem *mem)
{
	size_t n;

	for (n = 0; n < mem->size; n += SZ_256K) {
		memset(mem->vaddr + n, 0, min_t(size_t, mem->size - n, SZ_256K));
		cond_resched();
	}
	wmb();	/* write-combined: in memory before a device reads it */
}

/* Takes the oldest buffers out until the pool holds <keep> bytes and frees them; returns the bytes freed. */
static size_t plc_pool_trim(struct plc_device *plc, size_t keep)
{
	struct plc_pool *pool = &plc->pool;
	struct plc_pool_mem *mem, *next;
	LIST_HEAD(out);
	size_t freed = 0;

	spin_lock(&pool->lock);
	while (pool->bytes > keep) {
		mem = list_first_entry_or_null(&pool->clean, struct plc_pool_mem, node);
		if (!mem)
			mem = list_first_entry_or_null(&pool->dirty, struct plc_pool_mem, node);
		if (!mem)
			break;		/* the rest is being cleared */
		list_move_tail(&mem->node, &out);
		pool->bytes -= mem->size;
		freed += mem->size;
	}
	spin_unlock(&pool->lock);

	list_for_each_entry_safe(mem, next, &out, node) {
		dma_free_wc(plc->dev, mem->size, mem->vaddr, mem->dma_addr);
		kfree(mem);
	}
	return freed;
}

static void plc_pool_work(struct work_struct *work)
{
	struct plc_pool *pool = container_of(work, struct plc_pool, work);
	struct plc_pool_mem *mem;

	for (;;) {
		spin_lock(&pool->lock);
		mem = list_first_entry_or_null(&pool->dirty, struct plc_pool_mem, node);
		if (mem)
			list_del(&mem->node);
		spin_unlock(&pool->lock);
		if (!mem)
			return;
		plc_pool_clear(mem);
		spin_lock(&pool->lock);
		list_add_tail(&mem->node, &pool->clean);
		spin_unlock(&pool->lock);
	}
}

/* Zeroed memory of a freed buffer of this size, if there is one. */
static void *plc_pool_get(struct plc_device *plc, size_t size, dma_addr_t *dma_addr)
{
	struct plc_pool *pool = &plc->pool;
	struct plc_pool_mem *mem, *found = NULL;
	bool dirty = false;
	void *vaddr;

	if (size < PLC_POOL_MIN)
		return NULL;

	spin_lock(&pool->lock);
	list_for_each_entry(mem, &pool->clean, node) {
		if (mem->size == size) {
			found = mem;
			break;
		}
	}
	if (!found) {
		list_for_each_entry(mem, &pool->dirty, node) {
			if (mem->size == size) {
				found = mem;
				dirty = true;
				break;
			}
		}
	}
	if (found) {
		list_del(&found->node);
		pool->bytes -= size;
		pool->hits++;
	} else {
		pool->misses++;
	}
	spin_unlock(&pool->lock);
	if (!found)
		return NULL;

	if (dirty)
		plc_pool_clear(found);
	vaddr = found->vaddr;
	*dma_addr = found->dma_addr;
	kfree(found);
	return vaddr;
}

/* Keeps the memory of a buffer that is being freed; false: not kept, the caller frees it. */
static bool plc_pool_put(struct plc_device *plc, void *vaddr, dma_addr_t dma_addr, size_t size)
{
	size_t limit = (size_t)min(READ_ONCE(pool_mb), 1024U) * SZ_1M;
	struct plc_pool *pool = &plc->pool;
	struct plc_pool_mem *mem;

	if (size < PLC_POOL_MIN || size > limit) {
		plc_pool_trim(plc, limit);
		return false;
	}
	mem = kmalloc(sizeof(*mem), GFP_KERNEL | __GFP_NOWARN);
	if (!mem)
		return false;
	mem->vaddr = vaddr;
	mem->dma_addr = dma_addr;
	mem->size = size;

	plc_pool_trim(plc, limit - size);
	spin_lock(&pool->lock);
	list_add_tail(&mem->node, &pool->dirty);
	pool->bytes += size;
	spin_unlock(&pool->lock);
	queue_work(system_unbound_wq, &pool->work);
	return true;
}

static unsigned long plc_pool_count(struct shrinker *shrinker, struct shrink_control *sc)
{
	struct plc_device *plc = shrinker->private_data;
	unsigned long pages = READ_ONCE(plc->pool.bytes) >> PAGE_SHIFT;

	return pages ?: SHRINK_EMPTY;
}

static unsigned long plc_pool_scan(struct shrinker *shrinker, struct shrink_control *sc)
{
	struct plc_device *plc = shrinker->private_data;
	size_t bytes = READ_ONCE(plc->pool.bytes), want = sc->nr_to_scan << PAGE_SHIFT;
	size_t freed = plc_pool_trim(plc, bytes > want ? bytes - want : 0);

	return freed ? freed >> PAGE_SHIFT : SHRINK_STOP;
}

static void plc_pool_release(struct drm_device *drm, void *data)
{
	struct plc_device *plc = data;

	shrinker_free(plc->pool.shrinker);
	cancel_work_sync(&plc->pool.work);
	plc_pool_trim(plc, 0);
}

static int plc_pool_init(struct plc_device *plc)
{
	struct plc_pool *pool = &plc->pool;

	spin_lock_init(&pool->lock);
	INIT_LIST_HEAD(&pool->clean);
	INIT_LIST_HEAD(&pool->dirty);
	INIT_WORK(&pool->work, plc_pool_work);
	pool->shrinker = shrinker_alloc(0, "drm-pl-compositor-pool");
	if (!pool->shrinker)
		return -ENOMEM;
	pool->shrinker->count_objects = plc_pool_count;
	pool->shrinker->scan_objects = plc_pool_scan;
	pool->shrinker->batch = SZ_4M >> PAGE_SHIFT;	/* about one buffer */
	pool->shrinker->private_data = plc;
	shrinker_register(pool->shrinker);
	return drmm_add_action_or_reset(&plc->drm, plc_pool_release, plc);
}

static void plc_gem_free(struct drm_gem_object *obj)
{
	struct drm_gem_dma_object *dma_obj = to_drm_gem_dma_obj(obj);

	if (dma_obj->vaddr && plc_pool_put(to_plc(obj->dev), dma_obj->vaddr, dma_obj->dma_addr, obj->size))
		dma_obj->vaddr = NULL;
	drm_gem_dma_free(dma_obj);
}

/* drm_gem_dma_default_funcs with our own free: only for the dumb buffers from plc_gem_create(), never for imports */
static const struct drm_gem_object_funcs plc_gem_funcs = {
	.free		= plc_gem_free,
	.print_info	= drm_gem_dma_object_print_info,
	.get_sg_table	= drm_gem_dma_object_get_sg_table,
	.vmap		= drm_gem_dma_object_vmap,
	.mmap		= drm_gem_dma_object_mmap,
	.vm_ops		= &drm_gem_dma_vm_ops,
};

/* drm_gem_dma_create() with the memory from the pool where possible */
static struct drm_gem_dma_object *plc_gem_create(struct plc_device *plc, size_t size)
{
	struct drm_gem_dma_object *dma_obj;
	int ret;

	size = round_up(size, PAGE_SIZE);
	dma_obj = kzalloc(sizeof(*dma_obj), GFP_KERNEL);
	if (!dma_obj)
		return ERR_PTR(-ENOMEM);
	dma_obj->base.funcs = &plc_gem_funcs;
	ret = drm_gem_object_init(&plc->drm, &dma_obj->base, size);
	if (ret) {
		kfree(dma_obj);
		return ERR_PTR(ret);
	}
	ret = drm_gem_create_mmap_offset(&dma_obj->base);
	if (ret)
		goto error;

	dma_obj->vaddr = plc_pool_get(plc, size, &dma_obj->dma_addr);
	if (!dma_obj->vaddr)
		dma_obj->vaddr = dma_alloc_wc(plc->dev, size, &dma_obj->dma_addr, GFP_KERNEL | __GFP_NOWARN);
	/* the pool may hold what is missing */
	if (!dma_obj->vaddr && plc_pool_trim(plc, 0))
		dma_obj->vaddr = dma_alloc_wc(plc->dev, size, &dma_obj->dma_addr, GFP_KERNEL | __GFP_NOWARN);
	if (!dma_obj->vaddr) {
		ret = -ENOMEM;
		goto error;
	}
	return dma_obj;

error:
	drm_gem_object_put(&dma_obj->base);
	return ERR_PTR(ret);
}

/* ---------------------------------------------------------------------------------------------- device */

static int plc_dumb_create(struct drm_file *file_priv, struct drm_device *drm,
			   struct drm_mode_create_dumb *args)
{
	struct drm_gem_dma_object *dma_obj;
	int ret;

	args->pitch = ALIGN(DIV_ROUND_UP(args->width * args->bpp, 8), 64);
	/* Off 2026-12-25: buffer pool */
	/* return drm_gem_dma_dumb_create_internal(file_priv, drm, args); */
	args->size = (u64)args->pitch * args->height;
	dma_obj = plc_gem_create(to_plc(drm), args->size);
	if (IS_ERR(dma_obj))
		return PTR_ERR(dma_obj);
	ret = drm_gem_handle_create(file_priv, &dma_obj->base, &args->handle);
	drm_gem_object_put(&dma_obj->base);	/* the handle holds it now */
	return ret;
}

static struct drm_framebuffer *plc_fb_create(struct drm_device *drm, struct drm_file *file_priv,
					     const struct drm_format_info *info,
					     const struct drm_mode_fb_cmd2 *mode_cmd)
{
	unsigned int i;

	/* the line fetch reads whole 16-byte words from every row start (of every plane) */
	// Off 2026-12-19: plane 1 of NV formats too
	//if (mode_cmd->pitches[0] % 16 || mode_cmd->pitches[0] >= PLC_MAX_STRIDE)
	//	return ERR_PTR(-EINVAL);
	for (i = 0; i < info->num_planes; i++)
		if (mode_cmd->pitches[i] % 16 || mode_cmd->pitches[i] >= PLC_MAX_STRIDE)
			return ERR_PTR(-EINVAL);
	return drm_gem_fb_create(drm, file_priv, info, mode_cmd);
}

static const struct drm_mode_config_funcs plc_mode_config_funcs = {
	.fb_create	= plc_fb_create,
	.atomic_check	= drm_atomic_helper_check,
	.atomic_commit	= drm_atomic_helper_commit,
};

/*
 * drm_atomic_helper_commit_tail_rpm() (planes only on an active CRTC), and the first picture after a mode set waits
 * for "aosp,sync-frames" frames without data enable and "aosp,start-frames" empty frames.
 */
static void plc_atomic_commit_tail(struct drm_atomic_state *state)
{
	struct drm_device *drm = state->dev;
	struct plc_device *plc = to_plc(drm);
	int frames = start_frames >= 0 ? min(start_frames, 60) : min(plc->start_frames, 60U);
	int syncs;
	struct drm_crtc_state *crtc_state;
	struct drm_crtc *crtc;
	int i, n;

	drm_atomic_helper_commit_modeset_disables(drm, state);
	syncs = plc_sync_frames(plc);
	drm_atomic_helper_commit_modeset_enables(drm, state);

	for_each_new_crtc_in_state(state, crtc, crtc_state, i) {
		/* no_restart: the display has been following the core since the boot loader */
		if (!crtc_state->active || !drm_atomic_crtc_needs_modeset(crtc_state) || plc->no_restart)
			continue;
		for (n = 0; n < syncs; n++)
			drm_crtc_wait_one_vblank(crtc);
		if (syncs)
			plc_end_sync_frames(plc, crtc);
		for (n = 0; n < frames; n++)
			drm_crtc_wait_one_vblank(crtc);
	}

	drm_atomic_helper_commit_planes(drm, state, DRM_PLANE_COMMIT_ACTIVE_ONLY);
	drm_atomic_helper_fake_vblank(state);
	drm_atomic_helper_commit_hw_done(state);
	drm_atomic_helper_wait_for_vblanks(drm, state);
	drm_atomic_helper_cleanup_planes(drm, state);
}

/* planes only on an active CRTC: the first commit after enabling latches at its first vertical blanking */
static const struct drm_mode_config_helper_funcs plc_mode_config_helpers = {
	/* Off 2026-12-24: aosp,start-frames */
	/* .atomic_commit_tail = drm_atomic_helper_commit_tail_rpm, */
	.atomic_commit_tail = plc_atomic_commit_tail,
};

DEFINE_DRM_GEM_DMA_FOPS(plc_fops);

static const struct drm_driver plc_drm_driver = {
	.driver_features	= DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	DRM_GEM_DMA_DRIVER_OPS_WITH_DUMB_CREATE(plc_dumb_create),
	DRM_FBDEV_DMA_DRIVER_OPS,
	.fops			= &plc_fops,
	.name			= "pl-compositor",
	.desc			= "ZynqMP PL display compositor",
	.major			= 1,
	.minor			= 0,
};

static int plc_kms_init(struct plc_device *plc)
{
	struct drm_device *drm = &plc->drm;
	struct drm_connector *connector;
	int ret;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.funcs = &plc_mode_config_funcs;
	drm->mode_config.helper_private = &plc_mode_config_helpers;
	drm->mode_config.min_width = 1;
	drm->mode_config.min_height = 1;
	/* a row wider than a line buffer bank cannot be shown (CONFIG: 4096 in the ZCU104 designs) */
	drm->mode_config.max_width = plc->max_width;
	drm->mode_config.max_height = 4096;

	ret = plc_create_planes(plc);
	if (ret)
		return ret;

	ret = drm_crtc_init_with_planes(drm, &plc->crtc, &plc->planes[0], NULL, &plc_crtc_funcs, NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(&plc->crtc, &plc_crtc_helper_funcs);

	plc->encoder.possible_crtcs = drm_crtc_mask(&plc->crtc);
	ret = drm_simple_encoder_init(drm, &plc->encoder, DRM_MODE_ENCODER_NONE);
	if (ret)
		return ret;

	ret = drm_bridge_attach(&plc->encoder, &plc->fmt_bridge->bridge, NULL, DRM_BRIDGE_ATTACH_NO_CONNECTOR);
	if (ret)
		return dev_err_probe(plc->dev, ret, "attaching the DPSUB bridge\n");

	connector = drm_bridge_connector_init(drm, &plc->encoder);
	if (IS_ERR(connector))
		return PTR_ERR(connector);
	ret = drm_connector_attach_encoder(connector, &plc->encoder);
	if (ret)
		return ret;

	return drm_vblank_init(drm, 1);
}

static int plc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct plc_device *plc;
	u32 id, cfg, v;
	int irq, ret;

	plc = devm_drm_dev_alloc(dev, &plc_drm_driver, struct plc_device, drm);
	if (IS_ERR(plc))
		return PTR_ERR(plc);
	plc->dev = dev;
	spin_lock_init(&plc->ctrl_lock);
	platform_set_drvdata(pdev, plc);

	plc->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(plc->regs))
		return PTR_ERR(plc->regs);
	if (platform_get_resource(pdev, IORESOURCE_MEM, 1)) {
		plc->afi = devm_platform_ioremap_resource(pdev, 1);
		if (IS_ERR(plc->afi))
			return PTR_ERR(plc->afi);
	}
	id = plc_read(plc, PLC_ID);
	if (id != PLC_ID_VALUE)
		return dev_err_probe(dev, -ENODEV, "ID %08x, not a pl_compositor\n", id);
	cfg = plc_read(plc, PLC_CONFIG);
	plc->num_layers = min_t(u32, cfg & 0xf, PLC_MAX_LAYERS);
	plc->num_yuv = min_t(u32, (cfg >> 4) & 0xf, plc->num_layers);	/* 0 in cores before 2026-12-19 */
	plc->max_width = cfg >> 16;
	plc->scaler = cfg & PLC_CONFIG_SCALER;			/* 0 in cores before 2026-12-25 */
	if (!plc->num_layers || !plc->max_width)
		return dev_err_probe(dev, -ENODEV, "CONFIG %08x\n", cfg);

	if (!of_property_read_u32(dev->of_node, "aosp,lane-order", &v))
		plc->output |= (v & 7) << 4;
	if (of_property_read_bool(dev->of_node, "aosp,lsb-align"))
		plc->output |= PLC_OUTPUT_LSB;
	plc->sync_active_high = of_property_read_bool(dev->of_node, "aosp,sync-active-high");
	plc->port_shared = of_property_read_bool(dev->of_node, "aosp,port-shared-with-rgba2nv12");
	of_property_read_u32(dev->of_node, "aosp,start-frames", &plc->start_frames);
	of_property_read_u32(dev->of_node, "aosp,sync-frames", &plc->sync_frames);

	plc_raise_priority(plc);

	/* stopped, events cleared; with a boot picture: no interrupts, but running */
	plc->boot_picture = plc_boot_picture_on(plc);
	plc->boot_frames = plc_read(plc, PLC_FRAMES);
	plc->boot_time = ktime_get();
	plc_set_ctrl(plc, plc->boot_picture ? PLC_CTRL_ENABLE : 0, 0, false);
	plc_write(plc, PLC_STATUS, PLC_STATUS_EVENTS);

	plc->pclk = devm_clk_get(dev, "pclk");
	if (IS_ERR(plc->pclk))
		return dev_err_probe(dev, PTR_ERR(plc->pclk), "pixel clock\n");

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	/* the DPSUB with its live video input connected registers its bridge without a DRM device */
	plc->next_bridge = devm_drm_of_get_bridge(dev, dev->of_node, 0, 0);
	if (IS_ERR(plc->next_bridge))
		return dev_err_probe(dev, PTR_ERR(plc->next_bridge), "DPSUB bridge\n");

	plc->fmt_bridge = devm_drm_bridge_alloc(dev, struct plc_bridge, bridge, &plc_bridge_funcs);
	if (IS_ERR(plc->fmt_bridge))
		return PTR_ERR(plc->fmt_bridge);
	plc->fmt_bridge->plc = plc;

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(44));
	if (ret)
		return ret;

	ret = plc_pool_init(plc);
	if (ret)
		return ret;

	ret = plc_kms_init(plc);
	if (ret)
		return ret;

	ret = devm_request_irq(dev, irq, plc_irq, 0, dev_name(dev), plc);
	if (ret)
		return ret;

	drm_kms_helper_poll_init(&plc->drm);
	drm_mode_config_reset(&plc->drm);
	drm_debugfs_add_file(&plc->drm, "plc_status", plc_status_show, NULL);

	/*
	 * The boot picture needs its pixel clock until the first mode set, which goes on using it. Only here: a probe that is
	 * deferred must not switch it off again. Until now the DPSUB driver, which keeps a boot picture as well, holds it.
	 */
	if (plc->boot_picture && !clk_prepare_enable(plc->pclk)) {
		plc->pclk_on = true;
		dev_info(dev, "boot picture kept until the first mode is set\n");
	}

	ret = drm_dev_register(&plc->drm, 0);
	if (ret) {
		drm_kms_helper_poll_fini(&plc->drm);
		if (plc->pclk_on)
			clk_disable_unprepare(plc->pclk);
		return ret;
	}
	drm_client_setup_with_fourcc(&plc->drm, DRM_FORMAT_XRGB8888);

	dev_info(dev, "%u layers, %u pixel line buffers%s, lane order %u%s\n", plc->num_layers, plc->max_width,
		 plc->scaler ? ", scaler" : "",
		 (plc->output >> 4) & 7, plc->output & PLC_OUTPUT_LSB ? ", LSB aligned" : "");
	return 0;
}

static void plc_remove(struct platform_device *pdev)
{
	struct plc_device *plc = platform_get_drvdata(pdev);

	drm_dev_unregister(&plc->drm);
	drm_atomic_helper_shutdown(&plc->drm);
	drm_kms_helper_poll_fini(&plc->drm);
}

static void plc_shutdown(struct platform_device *pdev)
{
	struct plc_device *plc = platform_get_drvdata(pdev);

	drm_atomic_helper_shutdown(&plc->drm);
}

/*
 * System sleep: the display is switched off through an atomic commit (CRTC disable: core stopped, layers off, pixel
 * clock off) and the saved state is committed again at resume, which programs the timing and every layer afresh: also
 * right when the PL lost its registers in between.
 */
static int plc_pm_suspend(struct device *dev)
{
	struct plc_device *plc = dev_get_drvdata(dev);

	return drm_mode_config_helper_suspend(&plc->drm);
}

static int plc_pm_resume(struct device *dev)
{
	struct plc_device *plc = dev_get_drvdata(dev);

	/* as after probe: stopped, nothing pending (the registers may be at their reset values or not) */
	plc_set_ctrl(plc, 0, PLC_CTRL_ENABLE | PLC_CTRL_DONE_IRQ | PLC_CTRL_VBLANK_IRQ, false);
	plc_write(plc, PLC_STATUS, PLC_STATUS_EVENTS);
	return drm_mode_config_helper_resume(&plc->drm);
}

static DEFINE_SIMPLE_DEV_PM_OPS(plc_pm_ops, plc_pm_suspend, plc_pm_resume);

static const struct of_device_id plc_of_match[] = {
	{ .compatible = "aosp,pl-compositor" },
	{ }
};
MODULE_DEVICE_TABLE(of, plc_of_match);

static struct platform_driver plc_driver = {
	.probe		= plc_probe,
	.remove		= plc_remove,
	.shutdown	= plc_shutdown,
	.driver		= {
		.name		= "pl-compositor",
		.of_match_table	= plc_of_match,
		.pm		= pm_sleep_ptr(&plc_pm_ops),
		/* open DRM files reach the registers: no unbind through sysfs */
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(plc_driver);

MODULE_DESCRIPTION("ZynqMP PL display compositor DRM driver");
MODULE_LICENSE("GPL");
