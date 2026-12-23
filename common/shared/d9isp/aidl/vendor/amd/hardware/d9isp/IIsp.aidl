/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.d9isp;

import vendor.amd.hardware.d9isp.IspControl;
import vendor.amd.hardware.d9isp.IspPipeline;
import vendor.amd.hardware.d9isp.IspStatusEntry;

/**
 * d9ISP camera pipelines (unified d9isp kernel driver, one video capture node per d9isp_top): their V4L2 controls,
 * grouped by ISP block, status and registers, for tuning while a camera app streams. Errors:
 * ServiceSpecificException with the errno of the failed call.
 */
@VintfStability
interface IIsp {
    /** The pipelines found (d9isp video nodes), in video node order. */
    IspPipeline[] getPipelines();

    /** Every control of a pipeline with its current value, block by block (IspControl.block), bypass first. */
    IspControl[] getControls(int pipeline);

    /** Sets one control; returns the value the driver keeps (range, step). */
    long setControl(int pipeline, int id, long value);

    /**
     * Sets several controls in one VIDIOC_S_EXT_CTRLS: a cluster (colour matrix, offsets and saturation) reaches
     * the hardware together at one frame start.
     */
    void setControls(int pipeline, in int[] ids, in long[] values);

    /** Every writable control of the pipeline back to its default. */
    void resetControls(int pipeline);

    /** Status snapshot of every block (D9ISP_IOC_G_STATUS). */
    IspStatusEntry[] getStatus(int pipeline);

    /** Clears the CSI-2 receiver's sticky error counts (D9ISP_IOC_CLR_ERRORS). */
    void clearErrors(int pipeline);

    /** Raw register access (offset in the 1 MB d9isp_top window); debuggable builds only (else EPERM). */
    int readRegister(int pipeline, int offset);
    void writeRegister(int pipeline, int offset, int value);
}
