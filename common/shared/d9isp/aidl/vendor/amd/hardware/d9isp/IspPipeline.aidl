/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.d9isp;

/** One d9ISP pipeline: a d9isp video capture node and the sensor in front of it. */
@VintfStability
parcelable IspPipeline {
    /** Index for the other calls. */
    int index;
    /** The capture node, e.g. "/dev/video3". */
    String videoNode;
    /** The camera id under which the external camera HAL offers this node (CameraIdOffset + video node number). */
    String cameraId;
    /** The node's card name (driver: "<register base>.d9isp ..."). */
    String name;
    /** The bound sensor subdev ("" if none). */
    String sensor;
    /** 1 << block of the blocks in the bitstream (D9ISP_BLK_* of include/uapi/linux/d9isp.h). */
    int present;
}
