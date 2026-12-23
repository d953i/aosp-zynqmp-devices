// SPDX-License-Identifier: GPL-2.0
/*
 * d9ISP: CSI-2 receiver (d9isp_csi2rx, register map of the AMD MIPI CSI-2 RX subsystem)
 *
 * Copyright (C) 2026 Dmitriy Ivashin
 *
 * The sequences follow AMD's xilinx-csi2rxss.c (Copyright (C) 2016 - 2020 Xilinx, Inc.) with the local patches
 * that the d9ISP needs: the ISR is cleared after the soft reset at every start (patch 0010; the sensor finishes a
 * frame after the previous stop and leaves "line buffer full" behind), and CCR.ENABLE stays set at stop (no video
 * reset GPIO: clearing it is pointless and the AMD driver only does it with one). Data type, lanes and line buffer
 * are fixed in the bitstream; nothing here programs sizes.
 */

#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/iopoll.h>

#include "d9isp.h"

static inline u32 csi_rd(struct d9isp *isp, u32 reg)
{
	return isp_rd(isp, D9ISP_CSI2 + reg);
}

static inline void csi_wr(struct d9isp *isp, u32 reg, u32 val)
{
	isp_wr(isp, D9ISP_CSI2 + reg, val);
}

static int d9isp_csi2_soft_reset(struct d9isp *isp)
{
	u32 csr;
	int ret;

	csi_wr(isp, CSI_CCR, csi_rd(isp, CSI_CCR) | CSI_CCR_SOFTRESET);
	ret = readl_poll_timeout_atomic(isp->base + D9ISP_CSI2 + CSI_CSR, csr, !(csr & CSI_CSR_RIPCD), 1, 1000);
	csi_wr(isp, CSI_CCR, csi_rd(isp, CSI_CCR) & ~CSI_CCR_SOFTRESET);
	if (ret)
		dev_err(isp->dev, "CSI-2 soft reset timed out\n");
	return ret;
}

int d9isp_csi2_init(struct d9isp *isp)
{
	if (!isp_has(isp, D9ISP_BLK_CSI2RX))
		return 0;
	csi_wr(isp, CSI_GIER, 0);
	csi_wr(isp, CSI_IER, 0);
	d9isp_csi2_soft_reset(isp);
	csi_wr(isp, CSI_ISR, CSI_INT_ALL);
	return 0;
}

int d9isp_csi2_start(struct d9isp *isp)
{
	int ret;

	if (!isp_has(isp, D9ISP_BLK_CSI2RX))
		return 0;
	csi_wr(isp, CSI_CCR, csi_rd(isp, CSI_CCR) | CSI_CCR_ENABLE);
	ret = d9isp_csi2_soft_reset(isp);
	if (ret)
		return ret;
	/* left over from the previous stop (patch 0010) */
	csi_wr(isp, CSI_ISR, CSI_INT_ALL);
	csi_wr(isp, CSI_GIER, 0);
	csi_wr(isp, CSI_IER, CSI_IER_MASK);
	csi_wr(isp, CSI_GIER, 1);
	return 0;
}

void d9isp_csi2_stop(struct d9isp *isp)
{
	if (!isp_has(isp, D9ISP_BLK_CSI2RX))
		return;
	csi_wr(isp, CSI_IER, 0);
	csi_wr(isp, CSI_GIER, 0);
	/* CCR.ENABLE stays: no video reset GPIO on the d9ISP receiver */
}

irqreturn_t d9isp_csi2_irq(int irq, void *data)
{
	struct d9isp *isp = data;
	u32 st = csi_rd(isp, CSI_ISR) & CSI_INT_ALL;
	int i;

	if (!st)
		return IRQ_NONE;
	csi_wr(isp, CSI_ISR, st);

	/* short packets: the not-empty bit is set again as long as the FIFO holds any, so drain it */
	if (st & CSI_INT_SPFIFONE) {
		for (i = 0; i < 32 && (csi_rd(isp, CSI_CSR) & CSI_CSR_SPFIFONE); i++)
			csi_rd(isp, CSI_SPKTR);
		csi_wr(isp, CSI_ISR, CSI_INT_SPFIFONE);
	}

	isp->csi_isr_seen |= st;
	if (st & CSI_INT_FR)
		isp->csi_frames++;
	if (st & CSI_INT_ERRORS)
		isp->csi_errors++;
	if (st & CSI_INT_SLBF) {
		isp->csi_dropped++;
		dev_dbg_ratelimited(isp->dev, "CSI-2: line dropped (ISR %08x)\n", st);
	}
	return IRQ_HANDLED;
}

void d9isp_csi2_log_status(struct d9isp *isp)
{
	u32 csr;
	unsigned int i;

	if (!isp_has(isp, D9ISP_BLK_CSI2RX))
		return;
	csr = csi_rd(isp, CSI_CSR);
	dev_info(isp->dev, "csi2: frames %u, error interrupts %u, lines dropped %u, ISR bits seen %08x\n",
		 isp->csi_frames, isp->csi_errors, isp->csi_dropped, isp->csi_isr_seen);
	dev_info(isp->dev, "csi2: CSR %08x (long packets %u, line buffer full %u), clock lane stop %u\n", csr,
		 csr >> 16, !!(csr & BIT(1)), !!(csi_rd(isp, CSI_CLKINFR) & BIT(1)));
	for (i = 0; i < isp->lanes; i++)
		dev_info(isp->dev, "csi2: lane %u info %08x\n", i, csi_rd(isp, CSI_DLINFR(i)));
	for (i = 0; i < 4; i++) {
		u32 v1 = csi_rd(isp, CSI_VCINF1(i));

		if (v1)
			dev_info(isp->dev, "csi2: VC%u lines %u, bytes %u, data type %02x\n", i, v1 >> 16,
				 v1 & 0xffff, csi_rd(isp, CSI_VCINF2(i)) & 0x3f);
	}
}
