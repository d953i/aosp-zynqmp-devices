/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.rpu;

import vendor.amd.hardware.rpu.RpuState;

@VintfStability
parcelable RpuCoreInfo {
    /** Core number, 0..IRpu.getCoreCount()-1. */
    int core;
    /** remoteproc device name, e.g. "ffe00000.r5f". */
    String name;
    RpuState state = RpuState.UNKNOWN;
    /** Firmware file name (in /vendor/firmware) of the last or next start. */
    String firmware;
    /** The running firmware has an "rpmsg-raw" endpoint: IRpu.transact() can reach it. */
    boolean endpointAvailable;
}
