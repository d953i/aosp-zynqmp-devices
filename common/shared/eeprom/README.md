# Board ID EEPROM

`vendor.amd.hardware.eeprom` (AIDL, `IEeprom/default`): the EEPROM of the board, over the kernel's `at24` driver
(`CONFIG_EEPROM_AT24`; the device tree has the node, ZCU104: u23, M24C08, 1 KB, I2C1 behind the mux, address 0x54).

| Bytes | Content | Access |
|---|---|---|
| 0x000-0x0ff | factory board ID: serial number 0x00 (20 characters), MAC address 0x20, board name 0xd0, revision 0xe0 | read |
| 0x100-0x3ff | free | read, write |

The HAL never writes the factory area: U-Boot takes the MAC address and the serial number from it.

Test (root): `eeprom_tool id`, `eeprom_tool dump`, `eeprom_tool write 0x100 de ad be ef`.

Clients: platform-signed apps (`sepolicy/hal_eeprom_default.te`), Java library `vendor.amd.hardware.eeprom-V1-java`.

The serial number in Settings (About > Model) does not come from this HAL: U-Boot passes it to Android
(`androidboot.serialno`, `bootfw/u-boot-patches/0004`), from the EEPROM or, without one, the device DNA.
