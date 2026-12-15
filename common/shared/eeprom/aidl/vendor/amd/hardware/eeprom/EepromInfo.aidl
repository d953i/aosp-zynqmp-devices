/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.eeprom;

@VintfStability
parcelable EepromInfo {
    /** Kernel I2C device, "<bus>-<address>", e.g. "2-0054". */
    String device;
    /** Device type from the device tree, e.g. "24c08". */
    String type;
    /** Size in bytes. */
    int size;
    /** Read-only bytes at the start (factory board ID). */
    int protectedSize;
}
