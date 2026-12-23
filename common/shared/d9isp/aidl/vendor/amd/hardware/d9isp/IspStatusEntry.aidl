/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.d9isp;

/** One value of a pipeline's status snapshot (D9ISP_IOC_G_STATUS), for display. */
@VintfStability
parcelable IspStatusEntry {
    /** Stable key, e.g. "frames", "ae.mean", "ae.lines", "ae.again", "ae.dgain", "awb.gain.r", "csi.errors". */
    String key;
    /** Group (the block): "Pipeline", "CSI-2", "DPC", "LSC", "BNR", "AWB", "AE", "CCM", "Sharpening", "Writer". */
    String group;
    String label;
    /** The register value as read. */
    long raw;
    /** Formatted (Q-format gains as decimals, sizes as WxH, masks in hex). */
    String text;
}
