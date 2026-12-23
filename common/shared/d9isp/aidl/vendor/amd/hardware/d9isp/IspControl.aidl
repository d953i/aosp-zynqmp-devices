/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.d9isp;

/** One V4L2 control of a d9ISP pipeline (VIDIOC_QUERY_EXT_CTRL), with its current value. */
@VintfStability
parcelable IspControl {
    /** type: the V4L2 control types the driver uses */
    const int TYPE_INTEGER = 1;
    const int TYPE_BOOLEAN = 2;
    const int TYPE_MENU = 3;
    const int TYPE_BUTTON = 4;
    const int TYPE_INTEGER64 = 5;
    const int TYPE_INTEGER_MENU = 9;

    /** flags: V4L2_CTRL_FLAG_* */
    const int FLAG_GRABBED = 0x0002;
    const int FLAG_READ_ONLY = 0x0004;
    const int FLAG_INACTIVE = 0x0010;
    const int FLAG_VOLATILE = 0x0080;

    int id;
    String name;
    int type;
    long minimum;
    long maximum;
    long step;
    long defaultValue;
    long value;
    int flags;
    /** Menu item names by value (minimum .. maximum, "" where the driver skips one); empty for other types. */
    String[] menu;
    /** The ISP block the control belongs to: "DPC", "LSC", "BNR", "AWB", "AE", "Demosaic", "CCM", "Gamma",
     *  "Sharpening", "Scaler" or "Other". */
    String block;
    /** True for the block's bypass switch. */
    boolean bypass;
}
