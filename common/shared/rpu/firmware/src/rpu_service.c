/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * ZCU104 RPU service firmware (R5 core 0, bare metal, OpenAMP rpmsg), loaded by Linux remoteproc
 * (xlnx_r5_remoteproc) and used by Android's vendor.amd.hardware.rpu HAL.
 *
 * Based on AMD's openamp_echo_test (Vitis 2025.2, BSD-3-Clause). Differences:
 *  - the endpoint is announced as "rpmsg-raw", so Linux's rpmsg_char driver creates /dev/rpmsgN for it
 *    without an rpmsg_ctrl daemon;
 *  - "info" returns one text line (firmware version, core, OpenAMP/libmetal versions, uptime, counters);
 *  - "prime <N>" counts the primes below N (trial division by odd numbers, N <= 100000000) and returns
 *    "primes=<count> n=<N> us=<time on the R5>" (compute offload demo, RPU Demo app);
 *  - any other message is echoed back unchanged (ping / round-trip tests).
 */

#include <stdio.h>
#include <string.h>
#include "xil_printf.h"
#include "xiltimer.h"
#include <openamp/open_amp.h>
#include <openamp/version.h>
#include <metal/alloc.h>
#include <metal/log.h>
#include <metal/version.h>
#include "platform_info.h"

#define RPU_FW_VERSION     "1.2"
#define PRIME_MAX_N        100000000UL
#define RPMSG_SERVICE_NAME "rpmsg-raw"
#define SHUTDOWN_MSG       0xEF56A55A

#define LPRINTF(fmt, ...) xil_printf("%s():%u " fmt, __func__, __LINE__, ##__VA_ARGS__)
#define LPERROR(fmt, ...) LPRINTF("ERROR: " fmt, ##__VA_ARGS__)

static struct rpmsg_endpoint lept;
static uint32_t msg_count;
static uint64_t byte_count;

int32_t app(struct rpmsg_device *rdev, void *priv);

static uint32_t uptime_ms(void)
{
	XTime t;

	XTime_GetTime(&t);
	return (uint32_t)(t / (COUNTS_PER_SECOND / 1000U));
}

static uint64_t uptime_us(void)
{
	XTime t;

	XTime_GetTime(&t);
	return (uint64_t)t * 1000000ULL / COUNTS_PER_SECOND;
}

/* Primes below n, trial division by odd numbers up to sqrt (the same algorithm as the app's A53 version) */
static uint32_t count_primes(uint32_t n)
{
	uint32_t count = n > 2 ? 1 : 0; /* 2 */
	uint32_t i, d;

	for (i = 3; i < n; i += 2) {
		for (d = 3; d * d <= i; d += 2) {
			if (i % d == 0)
				break;
		}
		if (d * d > i)
			count++;
	}
	return count;
}

/* "prime <N>": parse N (decimal), count, reply with the count and the R5-side time */
static int prime_cmd(const char *data, size_t len, char *reply, size_t size)
{
	uint32_t n = 0, count;
	uint64_t t0, t1;
	size_t i;

	for (i = 6; i < len && data[i] >= '0' && data[i] <= '9'; i++) {
		n = n * 10U + (uint32_t)(data[i] - '0');
		if (n > PRIME_MAX_N)
			return snprintf(reply, size, "error: N > %lu", (unsigned long)PRIME_MAX_N);
	}
	t0 = uptime_us();
	count = count_primes(n);
	t1 = uptime_us();
	return snprintf(reply, size, "primes=%lu n=%lu us=%llu", (unsigned long)count, (unsigned long)n,
			(unsigned long long)(t1 - t0));
}

static int rpmsg_endpoint_cb(struct rpmsg_endpoint *ept, void *data, size_t len, uint32_t src, void *priv)
{
	char reply[160];
	int n;

	(void)priv;
	(void)src;

	if (len == sizeof(uint32_t) && *(uint32_t *)data == SHUTDOWN_MSG) {
		ML_INFO("shutdown message is received.\r\n");
		return RPMSG_SUCCESS;
	}

	msg_count++;
	byte_count += len;

	if (len > 6 && memcmp(data, "prime ", 6) == 0) {
		n = prime_cmd(data, len, reply, sizeof(reply));
		if (n < 0)
			return RPMSG_SUCCESS;
		if (n >= (int)sizeof(reply))
			n = sizeof(reply) - 1;
		if (rpmsg_send(ept, reply, n) < 0)
			ML_ERR("rpmsg_send failed\r\n");
		return RPMSG_SUCCESS;
	}

	if (len == 4 && memcmp(data, "info", 4) == 0) {
		/* 2026-12-18: board name from the build (build.ps1 -Board kv260 sets RPU_BOARD_KV260) */
		n = snprintf(reply, sizeof(reply),
			     /* "zcu104-rpu fw=%s core=%u openamp=%s libmetal=%s uptime_ms=%lu msgs=%lu bytes=%llu", */
#ifdef RPU_BOARD_KV260
			     "kv260-rpu fw=%s core=%u"
#else
			     "zcu104-rpu fw=%s core=%u"
#endif
			     " openamp=%s libmetal=%s uptime_ms=%lu msgs=%lu bytes=%llu",
			     RPU_FW_VERSION, (unsigned)XPAR_CPU_ID, openamp_version(), metal_ver(),
			     (unsigned long)uptime_ms(), (unsigned long)msg_count,
			     (unsigned long long)byte_count);
		if (n < 0)
			return RPMSG_SUCCESS;
		if (n >= (int)sizeof(reply))
			n = sizeof(reply) - 1;
		if (rpmsg_send(ept, reply, n) < 0)
			ML_ERR("rpmsg_send failed\r\n");
		return RPMSG_SUCCESS;
	}

	/* Echo */
	if (rpmsg_send(ept, data, (int32_t)len) < 0)
		ML_ERR("rpmsg_send failed\r\n");
	return RPMSG_SUCCESS;
}

static void rpmsg_service_unbind(struct rpmsg_endpoint *ept)
{
	(void)ept;
	ML_INFO("unexpected Remote endpoint destroy\r\n");
}

int32_t app(struct rpmsg_device *rdev, void *priv)
{
	int32_t ret;
	struct rproc_plat_info arg;

	arg.rpdev = rdev;
	arg.rproc = priv;

	ML_INFO("Try to create rpmsg endpoint %s.\r\n", RPMSG_SERVICE_NAME);
	ret = rpmsg_create_ept(&lept, rdev, RPMSG_SERVICE_NAME, RPMSG_ADDR_ANY, RPMSG_ADDR_ANY,
			       &rpmsg_endpoint_cb, &rpmsg_service_unbind);
	if (ret != 0) {
		ML_ERR("Failed to create endpoint.\r\n");
		return -1;
	}
	ML_INFO("Successfully created rpmsg endpoint.\r\n");

	return platform_poll_on_vdev_reset(&arg);
}

int main(int argc, char *argv[])
{
	void *platform = NULL;
	struct rpmsg_device *rpdev;
	int32_t ret;

	/* xiltimer starts the timer on first use: read it now, so uptime_ms counts from the firmware's start
	 * (the first "info" said uptime_ms=0, 2026-12-13) */
	(void)uptime_ms();
	LPRINTF("zcu104 rpu service %s, openamp %s, libmetal %s\r\n", RPU_FW_VERSION, openamp_version(),
		metal_ver());

	ret = platform_init(argc, argv, &platform);
	if (ret != 0) {
		LPERROR("Failed to initialize platform.\r\n");
		platform_cleanup(platform);
		while (1)
			;
	}

	/* If the host detaches, destroy the rpmsg device and create a new one */
	while (1) {
		rpdev = platform_create_rpmsg_vdev(platform, 0, VIRTIO_DEV_DEVICE, NULL, NULL);
		if (!rpdev) {
			ML_ERR("Failed to create rpmsg virtio device.\r\n");
			platform_cleanup(platform);
			while (1)
				;
		}
		app(rpdev, platform);
		platform_release_rpmsg_vdev(rpdev, platform);
	}

	return ret;
}
