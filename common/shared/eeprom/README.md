# Board ID EEPROM

`vendor.amd.hardware.eeprom` (AIDL, `IEeprom/default`): the EEPROM of the board, over the kernel's `at24` driver
(`CONFIG_EEPROM_AT24`; the device tree has the node, ZCU104: u23, M24C08, 1 KB, I2C1 behind the mux, address 0x54).

| Bytes | Content | Access |
|---|---|---|
| 0x000-0x0ff | factory board ID: serial number 0x00 (20 characters), MAC address 0x20, board name 0xd0, revision 0xe0 | read |
| 0x100-0x3ff | free | read, write |

The HAL never writes the factory area: U-Boot takes the MAC address and the serial number from it.

## KV260 (2026-12-18)

The HAL reads this format; the product `kv260` does not start it yet.

Two 24c64 (8 KB) on PS I2C1 (`i2c-1`, no mux): the K26 SOM's at 0x50 and the carrier's at 0x51. Both hold IPMI FRU
data (AMD's Kria format, as U-Boot's `board/xilinx/common/fru_ops.c` reads it): board area with manufacturer, product
name, serial number, part number and Xilinx's revision field; multirecord area with the Xilinx OEM record (0xd2,
version 0x31) that has the MAC address. The HAL takes the first EEPROM (lowest bus and address = the SOM's) and
reads the board ID from the FRU fields when the EEPROM starts with a valid FRU header (else the legacy layout above):

| Board ID | FRU field | SOM (1-0050) |
|---|---|---|
| name | board product name | SM-K26-XCL2GC-ED |
| serialNumber | board serial number | (12 characters) |
| revision | first custom field | A |
| macAddress | OEM record 0xd2 / 0x31 | eth0's address |

protectedSize is the FRU data rounded up to 32 bytes, at least 256 bytes; everything after it is free.

Test (root): `eeprom_tool id`, `eeprom_tool dump`, `eeprom_tool write 0x100 de ad be ef`.

Clients: platform-signed apps (`sepolicy/hal_eeprom_default.te`), Java library `vendor.amd.hardware.eeprom-V1-java`.

The serial number in Settings (About > Model) does not come from this HAL: U-Boot passes it to Android
(`androidboot.serialno`, `bootfw/u-boot-patches/0004`), from the EEPROM or, without one, the device DNA.
