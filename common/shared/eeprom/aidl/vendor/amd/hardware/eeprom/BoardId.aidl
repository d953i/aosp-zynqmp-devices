/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.eeprom;

@VintfStability
parcelable BoardId {
    /** Board name, e.g. "ZCU104". */
    String name;
    /** Board revision, e.g. "C". */
    String revision;
    /** Serial number of the board. */
    String serialNumber;
    /** Ethernet MAC address, "xx:xx:xx:xx:xx:xx". */
    String macAddress;
}
