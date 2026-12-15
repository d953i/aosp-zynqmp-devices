/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
package vendor.amd.hardware.eeprom;

import vendor.amd.hardware.eeprom.BoardId;
import vendor.amd.hardware.eeprom.EepromInfo;

/**
 * The board's ID EEPROM (ZCU104: M24C08, 1 KB, on PS I2C1), through the kernel's at24 driver.
 *
 * The first EepromInfo.protectedSize bytes hold the factory board ID (serial number, MAC address): they can be read,
 * never written through this HAL. The rest is free for the system's use.
 */
@VintfStability
interface IEeprom {
    /** Size and device of the EEPROM. EX_UNSUPPORTED_OPERATION if the board has none. */
    EepromInfo getInfo();

    /** The factory board ID; empty fields where the EEPROM has none (blank or another format). */
    BoardId getBoardId();

    /**
     * Reads length bytes from offset.
     * EX_ILLEGAL_ARGUMENT outside the EEPROM; EX_SERVICE_SPECIFIC with the errno on an I2C error.
     */
    byte[] read(in int offset, in int length);

    /**
     * Writes data at offset and reads it back.
     * EX_ILLEGAL_ARGUMENT outside the EEPROM, EX_SECURITY in the protected area, EX_SERVICE_SPECIFIC with the errno
     * on an I2C error (EIO: the data read back differs).
     */
    void write(in int offset, in byte[] data);
}
