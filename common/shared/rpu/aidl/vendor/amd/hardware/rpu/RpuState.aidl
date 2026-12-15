/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.rpu;

/** remoteproc states (/sys/class/remoteproc/remoteprocN/state). */
@VintfStability
@Backing(type="int")
enum RpuState {
    UNKNOWN = 0,
    OFFLINE = 1,
    RUNNING = 2,
    SUSPENDED = 3,
    CRASHED = 4,
    ATTACHED = 5,
    DETACHED = 6,
    DELETED = 7,
}
