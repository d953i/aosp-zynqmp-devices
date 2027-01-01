// SPDX-License-Identifier: GPL-2.0
/*
 * RGBA8888 -> NV12 conversion engine IP in the ZynqMP PL (hdl/rgba2nv12, board independent; DT compatible
 * "aosp,rgba2nv12"): converts the VCU
 * encoder's RGBA input in the PL instead of on the CPU. Memory to memory over its own AXI master (PS HPC1,
 * non-coherent), registers on HPM0_LPD, one level interrupt.
 *
 * /dev/rgba2nv12, ioctl RGBA2NV12_IOC_CONVERT (include/uapi/misc/rgba2nv12.h): source and destination are dma-bufs,
 * physically contiguous (no IOMMU in front of the PL), one conversion at a time, the call waits for the interrupt.
 *
 */

#include <linux/atomic.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/dma-buf.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/minmax.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/rgba2nv12.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <uapi/misc/rgba2nv12.h>

#define R2N_ID			0x00
#define R2N_CTRL		0x04
#define R2N_STATUS		0x08
#define R2N_WIDTH		0x0c
#define R2N_HEIGHT		0x10
#define R2N_SRC_STRIDE		0x14
#define R2N_DST_STRIDE		0x18
#define R2N_SRC_LO		0x20
#define R2N_SRC_HI		0x24
#define R2N_DSTY_LO		0x28
#define R2N_DSTY_HI		0x2c
#define R2N_DSTUV_LO		0x30
#define R2N_DSTUV_HI		0x34
#define R2N_CYCLES		0x38

#define R2N_ID_VALUE		0x52324e01
#define R2N_CTRL_START		BIT(0)
#define R2N_CTRL_IRQ_EN		BIT(1)
#define R2N_CTRL_SWAP_RB	BIT(2)
#define R2N_CTRL_SOFT_RESET	BIT(31)
#define R2N_STATUS_BUSY		BIT(0)
#define R2N_STATUS_DONE		BIT(1)
#define R2N_STATUS_ERROR	BIT(2)

#define R2N_MAX_STRIDE		0xffff0		/* 20-bit stride registers, multiples of 16 */
#define R2N_MAX_TIMEOUT_MS	2000U		/* a 4096x4096 frame takes ~20 ms */
#define R2N_ABORT_US		200000		/* for the bursts on the bus to complete after an abort */

/* open files: the encoder has the device open as long as a recording runs */
static atomic_t r2n_users = ATOMIC_INIT(0);

bool rgba2nv12_active(void)
{
	return atomic_read(&r2n_users) > 0;
}
EXPORT_SYMBOL_GPL(rgba2nv12_active);

struct r2n_dev {
	struct device *dev;
	void __iomem *regs;
	struct miscdevice misc;
	struct mutex lock;		/* one conversion at a time */
	struct completion done;
	u32 status;
	bool dead;			/* an abort did not finish: the engine may still be on the bus */
	u32 clock_hz;			/* engine clock = the unit of R2N_CYCLES, 0: no clock in the device tree */
};

/*
 * Attachments stay cached per open file (the encoder cycles through a few input and output buffers): attach and
 * detach on every frame cost more than the map. The map/unmap still runs per frame, the exporter's sync semantics
 * stay (DRM PRIME buffers: cached sg table, no CPU sync; cached heap buffers: CPU cache maintenance). A cached entry
 * holds a dma-buf reference: at most R2N_CACHE buffers stay alive past their owner until evicted or the file closes.
 */
#define R2N_CACHE		16

struct r2n_cached {
	struct dma_buf *dbuf;
	struct dma_buf_attachment *att;
	u64 used;
};

struct r2n_ctx {
	struct r2n_dev *r;
	struct mutex lock;		/* the cache, one call at a time per file */
	struct r2n_cached cache[R2N_CACHE];
	u64 tick;
};

struct r2n_buf {
	struct dma_buf_attachment *att;
	struct sg_table *sgt;
	enum dma_data_direction dir;
	dma_addr_t addr;
	size_t len;			/* contiguous bytes from addr */
};

static irqreturn_t r2n_irq(int irq, void *data)
{
	struct r2n_dev *r = data;
	u32 st = readl(r->regs + R2N_STATUS);

	if (!(st & R2N_STATUS_DONE))
		return IRQ_NONE;
	writel(R2N_STATUS_DONE | R2N_STATUS_ERROR, r->regs + R2N_STATUS);
	r->status = st;
	complete(&r->done);
	return IRQ_HANDLED;
}

/*
 * Stop a run: SOFT_RESET makes the engine stop issuing bursts; the ones already on the bus still complete (AXI has no
 * cancel), then BUSY drops. Until then it reads and writes the buffers, so they must stay mapped. (RTL before
 * 2026-12-17 reset at once, BUSY low immediately, with the bus possibly left in the middle of a burst.)
 */
static int r2n_abort(struct r2n_dev *r)
{
	u32 st;
	int ret;

	writel(R2N_CTRL_SOFT_RESET, r->regs + R2N_CTRL);
	ret = readl_poll_timeout(r->regs + R2N_STATUS, st, !(st & R2N_STATUS_BUSY), 100, R2N_ABORT_US);
	/* after it stopped: errors of the last bursts included */
	writel(R2N_STATUS_DONE | R2N_STATUS_ERROR, r->regs + R2N_STATUS);
	return ret;
}

static void r2n_put(struct r2n_buf *b)
{
	if (!IS_ERR_OR_NULL(b->sgt))
		dma_buf_unmap_attachment_unlocked(b->att, b->sgt, b->dir);
	memset(b, 0, sizeof(*b));
}

static void r2n_evict(struct r2n_cached *e)
{
	if (e->dbuf) {
		dma_buf_detach(e->dbuf, e->att);
		dma_buf_put(e->dbuf);
	}
	memset(e, 0, sizeof(*e));
}

/* the cached attachment of the dma-buf behind fd (new: attached, the least recently used entry evicted) */
static struct dma_buf_attachment *r2n_attach(struct r2n_ctx *x, int fd)
{
	struct r2n_cached *e = NULL, *lru = &x->cache[0];
	struct dma_buf_attachment *att;
	struct dma_buf *dbuf;
	int i;

	dbuf = dma_buf_get(fd);
	if (IS_ERR(dbuf))
		return ERR_CAST(dbuf);
	for (i = 0; i < R2N_CACHE; i++) {
		if (x->cache[i].dbuf == dbuf) {
			e = &x->cache[i];
			break;
		}
		if (x->cache[i].used < lru->used)
			lru = &x->cache[i];
	}
	if (e) {
		dma_buf_put(dbuf);	/* the entry holds its own reference */
	} else {
		att = dma_buf_attach(dbuf, x->r->dev);
		if (IS_ERR(att)) {
			dma_buf_put(dbuf);
			return att;
		}
		e = lru;		/* free entries have used == 0 */
		r2n_evict(e);
		e->dbuf = dbuf;
		e->att = att;
	}
	e->used = ++x->tick;
	return e->att;
}

/* map a dma-buf for the engine; only the physically contiguous start of it is usable */
static int r2n_get(struct r2n_ctx *x, int fd, enum dma_data_direction dir, struct r2n_buf *b)
{
	struct scatterlist *sg;
	dma_addr_t next = 0;
	unsigned int i;
	int ret;

	memset(b, 0, sizeof(*b));
	b->dir = dir;
	b->att = r2n_attach(x, fd);
	if (IS_ERR(b->att))
		return PTR_ERR(b->att);
	b->sgt = dma_buf_map_attachment_unlocked(b->att, dir);
	if (IS_ERR(b->sgt)) {
		ret = PTR_ERR(b->sgt);
		goto err;
	}
	for_each_sgtable_dma_sg(b->sgt, sg, i) {
		if (i == 0)
			b->addr = sg_dma_address(sg);
		else if (sg_dma_address(sg) != next)
			break;
		b->len += sg_dma_len(sg);
		next = sg_dma_address(sg) + sg_dma_len(sg);
	}
	return 0;
err:
	r2n_put(b);
	return ret;
}

static int r2n_convert(struct r2n_ctx *x, struct rgba2nv12_convert *c)
{
	struct r2n_dev *r = x->r;
	struct r2n_buf src, dst, dst_uv;
	struct r2n_buf *uv = &dst;
	u64 src_len, y_len, uv_len;
	dma_addr_t a_src, a_y, a_uv;
	unsigned long t;
	u32 ctrl;
	int ret;

	if (c->width < 32 || c->width > 4096 || (c->width & 3) || c->height < 2 || c->height > 4096 ||
	    (c->height & 1) || (c->src_stride & 15) || (c->dst_stride & 15) || c->src_stride < c->width * 4 ||
	    c->dst_stride < c->width || (c->src_offset & 15) || (c->dst_y_offset & 15) || (c->dst_uv_offset & 15) ||
	    c->src_stride > R2N_MAX_STRIDE || c->dst_stride > R2N_MAX_STRIDE || (c->flags & ~RGBA2NV12_FLAG_SWAP_RB))
		return -EINVAL;
	/* bytes used from each offset (at most 4096 rows of a 20-bit stride: no overflow) */
	src_len = (u64)(c->height - 1) * c->src_stride + c->width * 4;
	y_len = (u64)(c->height - 1) * c->dst_stride + c->width;
	uv_len = (u64)(c->height / 2 - 1) * c->dst_stride + c->width;

	ret = r2n_get(x, c->src_fd, DMA_TO_DEVICE, &src);
	if (ret)
		return ret;
	ret = r2n_get(x, c->dst_fd, DMA_FROM_DEVICE, &dst);
	if (ret)
		goto put_src;
	/* the same buffer as source and destination: two mappings of one attachment, and the engine reads ahead */
	if (dst.att == src.att) {
		ret = -EINVAL;
		goto put_dst;
	}
	if (c->dst_uv_fd >= 0 && c->dst_uv_fd != c->dst_fd) {
		ret = r2n_get(x, c->dst_uv_fd, DMA_FROM_DEVICE, &dst_uv);
		if (ret)
			goto put_dst;
		if (dst_uv.att == dst.att) {
			/* another fd of the Y buffer: one mapping is enough */
			r2n_put(&dst_uv);
		} else if (dst_uv.att == src.att) {
			ret = -EINVAL;
			r2n_put(&dst_uv);
			goto put_dst;
		} else {
			uv = &dst_uv;
		}
	}
	/*
	 * Offset first, then the length against what is left: the offsets are 64-bit values from user space, and a sum
	 * that wraps would pass a plain "end > len" test and point the engine outside the buffer.
	 */
	if (c->src_offset > src.len || src_len > src.len - c->src_offset ||
	    c->dst_y_offset > dst.len || y_len > dst.len - c->dst_y_offset ||
	    c->dst_uv_offset > uv->len || uv_len > uv->len - c->dst_uv_offset) {
		dev_dbg(r->dev, "buffer not contiguous or too small: %llu+%llu/%zu %llu+%llu/%zu %llu+%llu/%zu\n",
			c->src_offset, src_len, src.len, c->dst_y_offset, y_len, dst.len,
			c->dst_uv_offset, uv_len, uv->len);
		ret = -EINVAL;
		goto put_uv;
	}
	a_src = src.addr + c->src_offset;
	a_y = dst.addr + c->dst_y_offset;
	a_uv = uv->addr + c->dst_uv_offset;

	mutex_lock(&r->lock);
	if (r->dead) {
		ret = -EIO;
		goto unlock;
	}
	reinit_completion(&r->done);
	writel(c->width, r->regs + R2N_WIDTH);
	writel(c->height, r->regs + R2N_HEIGHT);
	writel(c->src_stride, r->regs + R2N_SRC_STRIDE);
	writel(c->dst_stride, r->regs + R2N_DST_STRIDE);
	writel(lower_32_bits(a_src), r->regs + R2N_SRC_LO);
	writel(upper_32_bits(a_src), r->regs + R2N_SRC_HI);
	writel(lower_32_bits(a_y), r->regs + R2N_DSTY_LO);
	writel(upper_32_bits(a_y), r->regs + R2N_DSTY_HI);
	writel(lower_32_bits(a_uv), r->regs + R2N_DSTUV_LO);
	writel(upper_32_bits(a_uv), r->regs + R2N_DSTUV_HI);
	ctrl = R2N_CTRL_IRQ_EN | ((c->flags & RGBA2NV12_FLAG_SWAP_RB) ? R2N_CTRL_SWAP_RB : 0);
	writel(ctrl | R2N_CTRL_START, r->regs + R2N_CTRL);

	t = wait_for_completion_timeout(&r->done, msecs_to_jiffies(clamp(c->timeout_ms ? c->timeout_ms : 100,
									 1U, R2N_MAX_TIMEOUT_MS)));
	if (!t) {
		/* the engine still owns the buffers until its bursts on the bus are through: abort, wait, then unmap */
		dev_err(r->dev, "timeout, status 0x%08x\n", readl(r->regs + R2N_STATUS));
		if (r2n_abort(r)) {
			/*
			 * It still runs on these buffers (hung bus): they get a reference that is never dropped, so
			 * their memory is never handed to anyone else (leaked on purpose), and the device takes no
			 * more work.
			 */
			dev_err(r->dev, "engine does not stop, status 0x%08x: disabled\n", readl(r->regs + R2N_STATUS));
			r->dead = true;
			get_dma_buf(src.att->dmabuf);
			get_dma_buf(dst.att->dmabuf);
			if (uv == &dst_uv)
				get_dma_buf(dst_uv.att->dmabuf);
		}
		ret = -ETIMEDOUT;
	} else if (r->status & R2N_STATUS_ERROR) {
		dev_err(r->dev, "engine error (AXI response or geometry), status 0x%08x\n", r->status);
		ret = -EIO;
	} else {
		c->cycles = readl(r->regs + R2N_CYCLES);
	}
unlock:
	mutex_unlock(&r->lock);

put_uv:
	if (uv == &dst_uv)
		r2n_put(&dst_uv);
put_dst:
	r2n_put(&dst);
put_src:
	r2n_put(&src);
	return ret;
}

static long r2n_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct r2n_ctx *x = f->private_data;
	struct rgba2nv12_convert c;
	int ret;

	if (cmd == RGBA2NV12_IOC_INFO) {
		struct rgba2nv12_info info = { .id = R2N_ID_VALUE, .clock_hz = x->r->clock_hz };

		return copy_to_user((void __user *)arg, &info, sizeof(info)) ? -EFAULT : 0;
	}
	if (cmd != RGBA2NV12_IOC_CONVERT)
		return -ENOTTY;
	if (copy_from_user(&c, (void __user *)arg, sizeof(c)))
		return -EFAULT;
	mutex_lock(&x->lock);
	ret = r2n_convert(x, &c);
	mutex_unlock(&x->lock);
	if (ret)
		return ret;
	if (copy_to_user((void __user *)arg, &c, sizeof(c)))
		return -EFAULT;
	return 0;
}

static int r2n_open(struct inode *inode, struct file *f)
{
	/* misc_open() set private_data to the miscdevice */
	struct r2n_dev *r = container_of(f->private_data, struct r2n_dev, misc);
	struct r2n_ctx *x = kzalloc(sizeof(*x), GFP_KERNEL);

	if (!x)
		return -ENOMEM;
	x->r = r;
	mutex_init(&x->lock);
	f->private_data = x;
	atomic_inc(&r2n_users);
	return 0;
}

static int r2n_release(struct inode *inode, struct file *f)
{
	struct r2n_ctx *x = f->private_data;
	int i;

	for (i = 0; i < R2N_CACHE; i++)
		r2n_evict(&x->cache[i]);
	mutex_destroy(&x->lock);
	kfree(x);
	atomic_dec(&r2n_users);
	return 0;
}

static const struct file_operations r2n_fops = {
	.owner = THIS_MODULE,
	.open = r2n_open,
	.release = r2n_release,
	.unlocked_ioctl = r2n_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

static int r2n_probe(struct platform_device *pdev)
{
	struct r2n_dev *r;
	struct clk *clk;
	u32 id;
	int irq, ret;

	r = devm_kzalloc(&pdev->dev, sizeof(*r), GFP_KERNEL);
	if (!r)
		return -ENOMEM;
	r->dev = &pdev->dev;
	mutex_init(&r->lock);
	init_completion(&r->done);

	/*
	 * The PL AXI clock, when the device tree names it: kept on by this driver too (without it the clock stays on
	 * only as long as another consumer of the PL clock does, and a register access without clock hangs the bus)
	 */
	clk = devm_clk_get_optional_enabled(&pdev->dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(&pdev->dev, PTR_ERR(clk), "clock\n");
	r->clock_hz = clk ? clk_get_rate(clk) : 0;

	r->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(r->regs))
		return PTR_ERR(r->regs);
	id = readl(r->regs + R2N_ID);
	if (id != R2N_ID_VALUE)
		return dev_err_probe(&pdev->dev, -ENODEV, "unexpected ID 0x%08x\n", id);

	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(40));
	if (ret)
		return ret;

	/* idle state: no run (one left by a previous kernel is stopped), nothing pending */
	ret = r2n_abort(r);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "engine busy, status 0x%08x\n", readl(r->regs + R2N_STATUS));

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;
	ret = devm_request_irq(&pdev->dev, irq, r2n_irq, 0, dev_name(&pdev->dev), r);
	if (ret)
		return ret;

	r->misc.minor = MISC_DYNAMIC_MINOR;
	r->misc.name = "rgba2nv12";
	r->misc.fops = &r2n_fops;
	r->misc.parent = &pdev->dev;
	ret = misc_register(&r->misc);
	if (ret)
		return ret;
	platform_set_drvdata(pdev, r);
	dev_info(&pdev->dev, "RGBA -> NV12 engine, irq %d, clock %u Hz\n", irq, r->clock_hz);
	return 0;
}

static void r2n_remove(struct platform_device *pdev)
{
	struct r2n_dev *r = platform_get_drvdata(pdev);

	misc_deregister(&r->misc);
}

static const struct of_device_id r2n_of_match[] = {
	{ .compatible = "aosp,rgba2nv12" },
	{ }
};
MODULE_DEVICE_TABLE(of, r2n_of_match);

static struct platform_driver r2n_driver = {
	.probe = r2n_probe,
	.remove = r2n_remove,
	.driver = {
		.name = "rgba2nv12",
		.of_match_table = r2n_of_match,
		/* open files use the device data and registers: no unbind through sysfs */
		.suppress_bind_attrs = true,
	},
};
module_platform_driver(r2n_driver);

MODULE_DESCRIPTION("ZynqMP PL RGBA8888 to NV12 converter");
MODULE_LICENSE("GPL");
MODULE_IMPORT_NS("DMA_BUF");
