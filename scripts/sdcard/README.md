# Android 17 for the AMD ZCU104 / Kria KV260 boards: SD card

| | |
|---|---|
| Product | `@@PRODUCT@@` (@@DESCRIPTION@@) |
| Build | `@@FINGERPRINT@@` |
| Made | @@DATE@@ |
| Image | `@@IMAGE@@` (@@SIZE@@ on the card; any card of **16 GB or more**; everything on it is erased) |
| SHA256 | `@@SHA256@@` (of the unpacked image; the writers check it) |

## 1. Write the card

Keep all files of this folder together. On Windows, copy the folder to a local disk first (an Administrator
window cannot see mapped network drives).

**Windows 10/11:** put the card in a card reader, double-click **`write_sd_windows.cmd`**, allow Administrator
rights, type the number of the SD card from the list, then `yes`. Writing and checking take about 10 minutes.
If Windows offers to format the card afterwards, click Cancel.

**Linux:** put the card in a card reader, then

```
sudo ./a17_sd_write.sh
```

pick the card (`/dev/sdX` or `/dev/mmcblkN`) from the list and type `yes`.

**Any system:** balenaEtcher or Rufus can write the `.zip` directly (no check of the result).

Both scripts only offer removable/USB/SD disks up to 512 GB, never the system disk, and check what they wrote.

## 2. Boot the board

**ZCU104:**

1. Power off. Put the card in the ZCU104 SD card slot.
2. Boot mode switch **SW6 = SD**: switch 1 ON, switches 2, 3, 4 OFF (mode 1110, UG1267 "SW6").
3. DisplayPort monitor on the DP connector, Ethernet cable (DHCP), USB keyboard/mouse on the USB 3.0 port
   (through a hub for more than one device).
4. Serial console (optional): the micro-USB UART connector, 115200 8N1, the PS UART0 port (FT4232 interface B;
   on Windows usually the lowest-numbered of the board's three COM ports).
5. Power on. The first boot formats the data partition and takes a few minutes; later boots are faster.

**KV260:** the board boots from QSPI, so our boot firmware (`BOOT.BIN` of `a17_5_bootfw.sh kv260`) must be in the
SOM's QSPI first (once). Then: card into the carrier's microSD slot, DisplayPort monitor, Ethernet, USB
keyboard/mouse, power on. There is no boot mode switch. Console: the carrier's micro-USB JTAG/UART connector, 115200
8N1.

ADB over Ethernet: `adb connect <board IP>:5555` (IP from the console: `ip addr show eth0`, or from your router).

**KV260: Android on the eMMC** (production SOM SM-K26 only, the starter-kit SOM has no eMMC). `a17_emmc_write.sh` runs on
the board and writes the same `.zip` to the eMMC; everything on the eMMC is erased. Start Android from the SD card, then
on the PC:

```
adb connect <board IP>:5555
adb root
adb connect <board IP>:5555
adb push <image>_a17_sd.img.zip <image>_a17_sd.img.sha256 a17_emmc_write.sh /data/local/tmp/
adb shell -t sh /data/local/tmp/a17_emmc_write.sh /data/local/tmp/<image>_a17_sd.img.zip
```

It also runs in Linux on the board: `sudo sh a17_emmc_write.sh <image>_a17_sd.img.zip`.
Afterwards power off and take the SD card out. At power-on the board starts an Android SD card if there is one, else any
other SD card (Linux), and without a card Android from the eMMC. This needs QSPI boot firmware from 2026-12-24 or later.

## What is on the card

| # | Partition | Size | Contents |
|---|---|---|---|
| 1 | boot | 128 MiB | FAT32 with `BOOT.BIN` (FSBL, PMU firmware, TF-A, U-Boot; ZCU104 with a PL design: + the bitstream). KV260: `BOOT.BIN` here is only a copy (the board boots from QSPI), `pl.bin` + `pl.scr` are the PL design |
| 2 | misc | 1 MiB | A/B boot control (U-Boot, update_engine) |
| 3, 4 | boot_a, boot_b | 64 MiB | kernel + ramdisk (both slots the same: the board boots a, falls back to b) |
| 5, 6 | vendor_boot_a, vendor_boot_b | 32 MiB | device tree + first-stage fstab (both slots) |
| 7 | metadata | 16 MiB | Android system metadata (formatted on first boot) |
| 8 | super | 8 GiB | system, vendor, system_ext, product (slots a and b; downloaded release images: slot a only, an update fills b) |
| 9 | userdata | @@USERDATA@@ | /data (formatted on first boot) |

Built with github.com/d953i/aosp-zynqmp-devices (`scripts/a17_6_build.sh`, `scripts/a17_7_sd_images.sh`).
