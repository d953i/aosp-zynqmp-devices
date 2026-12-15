// SPDX-License-Identifier: GPL-2.0
/*
 * Backlight device for a DisplayPort monitor through DDC/CI (VESA MCCS VCP 0x10, luminance) over the DP AUX channel's
 * I2C adapter. Lets Android set the brightness of an external monitor: drm_hwcomposer drives /sys/class/backlight.
 *
 * Bound to the I2C adapters of DisplayPort AUX channels ("ZynqMP DP AUX", any "DP AUX"/"DPDDC" adapter) at the
 * DDC/CI address 0x37 when they appear. The backlight is registered at once (drm_hwcomposer looks for backlights only
 * when the display comes up): with the monitor's VCP 0x10 maximum and value if it answers within the probe, else with
 * the MCCS default 0-100 while a background query reads the value once it answers. Writes are coalesced and sent at
 * most every DDCCI_GAP_MS (DDC/CI needs ~50 ms between messages), so dragging a brightness slider never blocks.
 * Only VCP 0x10 is used (the darkest step is the monitor's own luminance 0): dimming further with the R/G/B video
 * gains was tried and dropped (2026-12-15: three Sets per step are slow and the colour steps show on screen).
 *
 * Claude 2026-12-13, Set timing 2026-12-15
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#define DDCCI_ADDR		0x37	/* display, 7 bit (0x6e/0x6f on the wire) */
#define DDCCI_HOST		0x51	/* host source address */
#define DDCCI_REPLY_XOR		0x50	/* checksum seed of display replies (virtual host address) */
#define VCP_LUMINANCE		0x10
#define DDCCI_GAP_MS		50	/* minimum time between DDC/CI messages */
#define DDCCI_SET_GAP_MS	120	/* after a Set VCP: the LG FHD drops a Set 50 ms after a Set (100 ms works) */
#define DDCCI_BUSY_GAP_MS	200	/* the LG answers a Get within ~120 ms of a Set with a null message (busy) */
#define DDCCI_GET_TRIES		3	/* Get requests while the display answers with a null message */
#define DDCCI_REPLY_MS		40	/* display processing time before a reply can be read */
#define DDCCI_PROBE_TRIES	5

struct ddcci_bl {
	struct i2c_client *client;
	struct backlight_device *bl;
	struct mutex lock;		/* the DDC/CI bus, last_msg */
	struct delayed_work set_work;
	struct delayed_work query_work;	/* reads the monitor's value when the probe could not */
	int query_left;
	unsigned long last_msg;		/* jiffies of the last message */
	unsigned int gap_ms;		/* time the last message needs before the next one */
	int pending;			/* brightness to send, -1: none */
};

#define DDCCI_DEFAULT_MAX	100	/* MCCS luminance range of practically every monitor */
#define DDCCI_QUERY_TRIES	60	/* background queries, one per second */

static void ddcci_wait_gap(struct ddcci_bl *d)
{
	unsigned long next = d->last_msg + msecs_to_jiffies(d->gap_ms);

	if (time_before(jiffies, next))
		msleep(jiffies_to_msecs(next - jiffies));
}

/* one host -> display message: source, 0x80 | length, payload, checksum (XOR with the 0x6e destination) */
static int ddcci_send(struct ddcci_bl *d, const u8 *payload, int len)
{
	u8 buf[16];
	u8 chk = DDCCI_ADDR << 1;
	int i, ret;

	buf[0] = DDCCI_HOST;
	buf[1] = 0x80 | len;
	memcpy(buf + 2, payload, len);
	for (i = 0; i < len + 2; i++)
		chk ^= buf[i];
	buf[len + 2] = chk;
	ddcci_wait_gap(d);
	ret = i2c_master_send(d->client, buf, len + 3);
	d->last_msg = jiffies;
	d->gap_ms = payload[0] == 0x03 ? DDCCI_SET_GAP_MS : DDCCI_GAP_MS;
	return ret == len + 3 ? 0 : (ret < 0 ? ret : -EIO);
}

static int ddcci_get_vcp(struct ddcci_bl *d, u8 code, int *max, int *cur)
{
	const u8 req[2] = { 0x01, code };
	u8 r[11];
	u8 chk = DDCCI_REPLY_XOR;
	int i, t, ret;

	for (t = 0; t < DDCCI_GET_TRIES; t++) {
		ret = ddcci_send(d, req, sizeof(req));
		if (ret) {
			dev_warn_ratelimited(&d->client->dev, "VCP %02x request: %d\n", code, ret);
			return ret;
		}
		msleep(DDCCI_REPLY_MS);
		ret = i2c_master_recv(d->client, r, sizeof(r));
		d->last_msg = jiffies;
		if (ret != sizeof(r)) {
			dev_warn_ratelimited(&d->client->dev, "VCP %02x reply read: %d\n", code, ret);
			return ret < 0 ? ret : -EIO;
		}
		if ((r[1] & 0x7f) == 8 && r[2] == 0x02)
			break;
		/* no VCP reply, e.g. a null message (6e 80 be): display busy, ask again after a longer pause */
		d->gap_ms = DDCCI_BUSY_GAP_MS;
	}
	for (i = 0; i < 10; i++)
		chk ^= r[i];
	/* 0x6e, 0x88, VCP reply 0x02, result 0 (no error), code, type, max hi/lo, current hi/lo, checksum */
	if ((r[1] & 0x7f) != 8 || r[2] != 0x02 || r[3] != 0x00 || r[4] != code || r[10] != chk) {
		dev_warn_ratelimited(&d->client->dev, "bad VCP %02x reply %*ph\n", code, (int)sizeof(r), r);
		return -EIO;
	}
	*max = (r[6] << 8) | r[7];
	*cur = (r[8] << 8) | r[9];
	return 0;
}

static int ddcci_set_vcp(struct ddcci_bl *d, u8 code, int value)
{
	const u8 req[4] = { 0x03, code, value >> 8, value & 0xff };

	return ddcci_send(d, req, sizeof(req));
}

static void ddcci_set_work(struct work_struct *work)
{
	struct ddcci_bl *d = container_of(to_delayed_work(work), struct ddcci_bl, set_work);
	int value, ret;

	mutex_lock(&d->lock);
	value = d->pending;
	d->pending = -1;
	if (value >= 0) {
		ret = ddcci_set_vcp(d, VCP_LUMINANCE, value);
		if (ret)
			dev_warn_ratelimited(&d->client->dev, "set brightness %d: %d\n", value, ret);
	}
	mutex_unlock(&d->lock);
}

static int ddcci_bl_update_status(struct backlight_device *bl)
{
	struct ddcci_bl *d = bl_get_data(bl);

	/* screen off/on is DPMS on the DP link; the monitor's luminance only follows brightness */
	if (backlight_is_blank(bl))
		return 0;
	mutex_lock(&d->lock);
	d->pending = backlight_get_brightness(bl);
	mutex_unlock(&d->lock);
	/* coalesce: the work sends the latest value, DDCCI_GAP_MS after the previous message */
	mod_delayed_work(system_wq, &d->set_work, msecs_to_jiffies(DDCCI_GAP_MS));
	return 0;
}

static const struct backlight_ops ddcci_bl_ops = {
	.update_status = ddcci_bl_update_status,
};

/*
 * At early boot the DP link (and the monitor's DDC/CI) may not answer yet, but drm_hwcomposer looks for backlights
 * only once, when the display comes up: the device is registered with the MCCS default range right away and the
 * monitor's real value is read here, once it answers (seen on the ZCU104: one boot answered at probe, the next not).
 */
static void ddcci_query_work(struct work_struct *work)
{
	struct ddcci_bl *d = container_of(to_delayed_work(work), struct ddcci_bl, query_work);
	int max = 0, cur = 0, ret;

	mutex_lock(&d->lock);
	ret = ddcci_get_vcp(d, VCP_LUMINANCE, &max, &cur);
	mutex_unlock(&d->lock);
	if (!ret && max > 0) {
		if (max != d->bl->props.max_brightness)
			dev_warn(&d->client->dev, "monitor luminance range 0-%d, using 0-%d\n", max,
				 d->bl->props.max_brightness);
		/* a brightness set meanwhile wins over the monitor's own value */
		if (d->pending < 0 && cur <= d->bl->props.max_brightness)
			d->bl->props.brightness = cur;
		dev_info(&d->client->dev, "DDC/CI answers: brightness %d of %d\n", cur, max);
		return;
	}
	if (--d->query_left > 0)
		schedule_delayed_work(&d->query_work, HZ);
	else
		dev_warn(&d->client->dev, "monitor never answered DDC/CI luminance queries (%d)\n", ret);
}

static int ddcci_bl_probe(struct i2c_client *client)
{
	struct backlight_properties props = {};
	struct ddcci_bl *d;
	int max = 0, cur = 0, ret = -EIO, i;

	d = devm_kzalloc(&client->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->client = client;
	d->pending = -1;
	d->gap_ms = DDCCI_GAP_MS;
	d->last_msg = jiffies - msecs_to_jiffies(DDCCI_GAP_MS);
	mutex_init(&d->lock);
	INIT_DELAYED_WORK(&d->set_work, ddcci_set_work);
	INIT_DELAYED_WORK(&d->query_work, ddcci_query_work);

	mutex_lock(&d->lock);
	for (i = 0; i < DDCCI_PROBE_TRIES && ret; i++)
		ret = ddcci_get_vcp(d, VCP_LUMINANCE, &max, &cur);
	mutex_unlock(&d->lock);

	props.type = BACKLIGHT_RAW;
	/*
	 * Linear: Android's brightness is a linear luminance target and the monitor maps its 0-max luminance setting
	 * itself; drm_hwcomposer then passes it through (with "non-linear" it applied an HLG curve on top: 0.2 -> 69 %)
	 */
	props.scale = BACKLIGHT_SCALE_LINEAR;
	if (!ret && max > 0) {
		props.max_brightness = max;
		props.brightness = min(cur, max);
	} else {
		props.max_brightness = DDCCI_DEFAULT_MAX;
		props.brightness = DDCCI_DEFAULT_MAX;
	}
	d->bl = devm_backlight_device_register(&client->dev, "ddcci-dp", &client->dev, d, &ddcci_bl_ops, &props);
	if (IS_ERR(d->bl))
		return PTR_ERR(d->bl);
	i2c_set_clientdata(client, d);
	if (!ret && max > 0) {
		dev_info(&client->dev, "DDC/CI backlight on %s: brightness %d of %d\n", client->adapter->name, cur, max);
	} else {
		dev_info(&client->dev, "DDC/CI backlight on %s: no answer yet (%d), querying in the background\n",
			 client->adapter->name, ret);
		d->query_left = DDCCI_QUERY_TRIES;
		schedule_delayed_work(&d->query_work, HZ);
	}
	return 0;
}

static void ddcci_bl_remove(struct i2c_client *client)
{
	struct ddcci_bl *d = i2c_get_clientdata(client);

	if (d) {
		cancel_delayed_work_sync(&d->query_work);
		cancel_delayed_work_sync(&d->set_work);
	}
}

static const struct i2c_device_id ddcci_bl_id[] = {
	{ "ddcci-dp-bl" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, ddcci_bl_id);

static struct i2c_driver ddcci_bl_driver = {
	.driver = {
		.name = "ddcci-dp-bl",
	},
	.probe = ddcci_bl_probe,
	.remove = ddcci_bl_remove,
	.id_table = ddcci_bl_id,
};

/* -- instantiate on DisplayPort AUX I2C adapters */

static bool ddcci_is_dp_aux(struct i2c_adapter *adap)
{
	return strstr(adap->name, "DP AUX") || strstr(adap->name, "DPDDC");
}

static int ddcci_attach(struct device *dev, void *unused)
{
	struct i2c_board_info info = { I2C_BOARD_INFO("ddcci-dp-bl", DDCCI_ADDR) };
	struct i2c_adapter *adap = i2c_verify_adapter(dev);

	if (adap && ddcci_is_dp_aux(adap)) {
		struct i2c_client *c = i2c_new_client_device(adap, &info);

		if (IS_ERR(c))
			dev_dbg(dev, "ddcci-dp-bl: %ld\n", PTR_ERR(c));
	}
	return 0;
}

/* outside the adapter's registration: scan all adapters (an existing client makes the second attach -EBUSY) */
static void ddcci_scan_work_fn(struct work_struct *work)
{
	i2c_for_each_dev(NULL, ddcci_attach);
}
static DECLARE_WORK(ddcci_scan_work, ddcci_scan_work_fn);

static int ddcci_bus_notify(struct notifier_block *nb, unsigned long action, void *data)
{
	struct i2c_adapter *adap = i2c_verify_adapter(data);

	if (action == BUS_NOTIFY_ADD_DEVICE && adap && ddcci_is_dp_aux(adap))
		schedule_work(&ddcci_scan_work);
	return NOTIFY_DONE;
}

static struct notifier_block ddcci_bus_nb = {
	.notifier_call = ddcci_bus_notify,
};

static int __init ddcci_bl_init(void)
{
	int ret = i2c_add_driver(&ddcci_bl_driver);

	if (ret)
		return ret;
	bus_register_notifier(&i2c_bus_type, &ddcci_bus_nb);
	schedule_work(&ddcci_scan_work);
	return 0;
}
module_init(ddcci_bl_init);

static void __exit ddcci_bl_exit(void)
{
	bus_unregister_notifier(&i2c_bus_type, &ddcci_bus_nb);
	cancel_work_sync(&ddcci_scan_work);
	i2c_del_driver(&ddcci_bl_driver);
}
module_exit(ddcci_bl_exit);

MODULE_DESCRIPTION("DDC/CI backlight for DisplayPort monitors (MCCS VCP 0x10)");
MODULE_LICENSE("GPL");
