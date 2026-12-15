# aosp-zynqmp-devices

AOSP 17 QPR2 (Android 17) for AMD Zynq UltraScale+ MPSoC (ZynqMP) boards: device configuration, build scripts and
patches. Supported board: **AMD ZCU104** (XCZU7EV-2), product `zcu104`.

The repo manifest [d953i/mpsoc-manifest, branch `zynqmp-android17-qpr2`](https://github.com/d953i/mpsoc-manifest/tree/zynqmp-android17-qpr2)
puts this repository at `device/amd` in the AOSP tree, next to:

| Tree path | What |
|---|---|
| `vendor/amd/kernel_common` | Google's Android common kernel android17-6.18 (Android 17 accepts only 6.18 kernels) |
| `vendor/amd/kernel_prebuilts/*` | the kernel's Rust toolchain, bindgen and pahole pins |
| `vendor/amd/bootloader/*` | AMD `xilinx_v2026.2` FSBL/PMU firmware (embeddedsw), TF-A, U-Boot |
| `vendor/amd/external/*` | GloDroid's graphics stack: aospext (Mesa lima for the Mali-400 MP2 via meson), minigbm |

## Contents

1. [Features](#1-features)
2. [What you need](#2-what-you-need)
3. [Get the source](#3-get-the-source)
4. [Build](#4-build)
5. [Put it on the board](#5-put-it-on-the-board): [SD card](#51-sd-card), [M.2 SATA SSD](#52-m2-sata-ssd),
   [updates](#53-updates)
6. [Using the board](#6-using-the-board)
7. [Repository layout](#7-repository-layout)
8. [Licences](#8-licences)

## 1. Features

Android 17 QPR2 on Google's Android common kernel 6.18, SELinux enforcing, with the ZynqMP's hardware put to work:
video encode and decode in the VCU, display composition in the PL, the Cortex-R5F cores as an Android service.

### Platform

| | |
|---|---|
| **Board** | AMD ZCU104 (rev C / 1.x), XCZU7EV-2-FFVC1156: 4x Cortex-A53, 2x Cortex-R5F, Mali-400 MP2, VCU, 504K logic cells |
| **Android** | AOSP 17 QPR2 (`android17-qpr2-release`), `zcu104-cp4a-userdebug`, 64-bit only, target level 202604, API 37 |
| **Kernel** | ACK android17-6.18 (`gki_defconfig` + Android base config + a ZynqMP fragment), one Image, drivers built in |
| **Boot** | AMD `xilinx_v2026.2` FSBL, PMU firmware, TF-A, U-Boot with Android A/B slots and fastboot over Ethernet |
| **Storage** | microSD card or M.2 SATA SSD for Android (BOOT.BIN always on the SD card); metadata encryption + FBE v2 |

### Clocks

| Domain | Clock |
|---|---|
| APU, 4x Cortex-A53 | 1333 MHz |
| GPU, Mali-400 MP2 | 600 MHz |
| PS DDR4 (SODIMM) | DDR4-2400 |
| PL logic: compositor, RGBA->NV12, VCU AXI ports | 333 MHz (the PS-PL / VCU AXI limit) |
| VCU register bus (AXI-Lite) | 100 MHz, own clock domain with clock-domain crossing to the 333 MHz bus |
| DisplayPort pixel clock | up to 300 MHz |

### Hardware support

| Hardware | Android |
|---|---|
| **DisplayPort** (PS DPSUB) | every mode in the monitor's EDID, 1280x720 by default; drm_hwcomposer on the PL compositor's planes |
| **DisplayPort audio** | the monitor's speakers are Android's audio output |
| **Monitor brightness** | Android's brightness slider sets the monitor's luminance over DDC/CI (kernel backlight driver) |
| **GPU** | Mali-400 MP2 with Mesa lima (OpenGL ES 2.0), GloDroid's minigbm gralloc |
| **VCU encoder** | H.264 in MediaCodec (`c2.v4l2.avc.encoder`), fed by the PL RGBA->NV12 converter: screen recording, scrcpy |
| **VCU decoder** | H.264 / HEVC in MediaCodec (`c2.vcu.avc.decoder`, `c2.vcu.hevc.decoder`), 8-bit 4:2:0, zero-copy, bit-exact |
| **Cortex-R5F** | both cores as remoteproc, core 0 with rpmsg firmware, AIDL HAL `vendor.amd.hardware.rpu` |
| **Board EEPROM** | board serial number as the Android serial number (`adb devices`, Settings); AIDL HAL `vendor.amd.hardware.eeprom` |
| **Ethernet** | GEM3 1 Gbit/s, DHCP; MAC address from the board EEPROM; adb over TCP |
| **USB 3.0 host** | keyboard, mouse, storage, UVC webcams (external camera provider) |
| **M.2 SATA** | Android on an SSD, fastboot writes it over Ethernet |
| **Serial console** | USB-UART, 115200 8N1 |

### PL design `zcu104_vcu`

The default PL design (`scripts/zcu104_pl.conf`, prebuilt `bootfw/xsa/zcu104_vcu.xsa`) uses no PL pins and no PL
DDR: it runs on any stock ZCU104.

- **8-plane display compositor** (DRM device `pl-compositor`, live input of the PS DisplayPort): drm_hwcomposer puts
  the Android layers on hardware planes, so the Mali-400 no longer composes the screen (wallpaper, launcher, apps and
  video on their own planes).
- **RGBA->NV12 converter** (`/dev/rgba2nv12`): turns the screen into the VCU encoder's input in under 1 ms per 720p
  frame, instead of a GPU pass per frame.
- **VCU** (Allegro DVT encoder + AMD al5d decoder), its firmware in the image.

Decoder speed, frames shown by the player on the 1280x720 screen:

| Clip | Frames/s |
|---|---|
| H.264 720p30 | 30 |
| HEVC 1080p30 | 30 |
| H.264 1080p60 | 40 |

### Apps and tools in the image

| What | |
|---|---|
| **Video demo** | [Next Player](https://github.com/anilbeesetti/nextplayer) and two Big Buck Bunny clips with sound (H.264 720p30, HEVC 1080p30) in `Movies/Demo`, decoded by the VCU |
| **RpuDemo** | app for the Cortex-R5F: start/stop the core, rpmsg round trip (~1 ms), counting primes on the R5 next to the same code in Java on an A53 |
| **`rpu_tool`** | R5 cores from the shell: status, start, stop, info, send, ping |
| **`eeprom_tool`** | board ID and the EEPROM's free area from the shell |
| **`c2dec_test`** | VCU decoder test: speed and an md5 of the decoded frames (userdebug) |
| **`r2n_test`** | RGBA->NV12 converter test: bit-exact check and timing (userdebug) |

### Build and flash

- Six build steps from an empty folder to an SD card image (section 4): kernel, boot firmware, AOSP, SD package.
- SD card writers for Linux and Windows with a read-back check; updates over Ethernet with fastboot, user data kept.
- Android on the SD card or the SSD, switchable without reflashing; both A/B slots filled, U-Boot falls back to b.

## 2. What you need

**Build host**
- Ubuntu 24.04 (x86-64), 16+ cores, 32 GB+ RAM (64 GB better), ~350 GB free disk (sources ~120 GB, build ~110 GB,
  SD package and logs).
- AMD Vivado/Vitis 2025.2 installed at `/tools/2025.2` (the boot firmware needs its MicroBlaze/Arm toolchains and
  bootgen; another path: `ToolsPath=/path/to/2025.2/Vivado`). Vivado itself is only needed to rebuild the PL design.
- sudo rights (the host setup installs packages).

**Board**
- AMD ZCU104 (rev C or 1.x) with its 12 V supply.
- microSD card, 16 GB or more (always needed: it holds BOOT.BIN).
- DisplayPort monitor, Ethernet with DHCP, USB keyboard/mouse (a hub for more than one device).
- Optional: M.2 SATA SSD (Android runs faster from it; the board's M.2 slot is SATA only).
- Optional: micro-USB cable to the board's USB-UART for the serial console.

**PC for flashing** (Linux or Windows): an SD card reader, and `fastboot` (Android SDK platform-tools) for updates
over Ethernet.

## 3. Get the source

```
mkdir -p ~/bin
curl -sSf https://storage.googleapis.com/git-repo-downloads/repo > ~/bin/repo
chmod a+x ~/bin/repo
export PATH=~/bin:$PATH
mkdir ~/aosp17_zynqmp && cd ~/aosp17_zynqmp
repo init -u https://github.com/d953i/mpsoc-manifest -b zynqmp-android17-qpr2 --depth=1
repo sync -c -j6 --no-tags --no-clone-bundle
```

The sync downloads ~70 GB and takes 1.5-2 hours. If it stops (network), run `repo sync` again: it continues. Every
project is pinned (`aosp-android17-qpr2.xml`), so a sync later gives the same tree.

## 4. Build

The steps are in `device/amd/scripts` and work from any folder (they find the tree themselves). Run them in order:

```
cd ~/aosp17_zynqmp/device/amd/scripts
./a17_1_host_setup.sh
./a17_3_prep_device.sh
./a17_4_kernel.sh zcu104
./a17_5_bootfw_zcu104.sh zcu104
./a17_6_build.sh zcu104
./a17_7_sd_images.sh zcu104
```

| Step | Time | Result |
|------|------|--------|
| `a17_1_host_setup.sh` | 2 min, once | apt packages, repo >= 2.74, Python venv `.venv` (meson, ninja, mako) |
| `a17_3_prep_device.sh` | 5 min | `vendor/amd` board files, GloDroid + our patches applied |
| `a17_4_kernel.sh` | 10 min | kernel `Image` + device tree in `vendor/amd/zcu104/kernel` |
| `a17_5_bootfw_zcu104.sh` | 5 min | `vendor/amd/zcu104/bootfw/BOOT.BIN` (FSBL, PMU firmware, TF-A, U-Boot, PL bitstream) |
| `a17_6_build.sh` | ~2 h first time | Android images in `out_amd_zcu104/target/product/zcu104` |
| `a17_7_sd_images.sh` | 10 min | `out_amd_zcu104/deploy/` (images + flash scripts), `out_amd_zcu104/sdcard/` (SD card package) |

Each step prints its progress, keeps a log in `out_amd_zcu104/` and stops with a message when something fails.
`a17_3` and `a17_4` can be run again any time: they reset the projects they patch and apply everything again.

Options (environment variables, e.g. `JOBS=8 ./a17_6_build.sh zcu104`):
- `JOBS=<n>`: parallel jobs (kernel default 4, AOSP build default all cores).
- `ToolsPath=<Vivado 2025.2 folder>` for `a17_5`.
- PL design: `zcu104_pl.conf` in this folder (`ZCU104_PL=zcu104_vcu` or empty for no PL design). After changing it
  run `a17_4` to `a17_7` again and flash **all** images: BOOT.BIN (bitstream) and the device tree must match, the PL
  nodes hang the bus without the bitstream.

## 5. Put it on the board

Boot mode switch **SW6 = SD** for every setup below: switch 1 ON, switches 2, 3, 4 OFF (mode 1110). The ZynqMP boot
ROM cannot boot from SATA, so BOOT.BIN is always on the SD card; Android itself lives on the SD card or the SSD.

### 5.1 SD card

Writes the whole card (everything on it is erased): partition table, BOOT.BIN, both A/B slots, empty user data.

1. Copy `out_amd_zcu104/sdcard/` to the PC with the card reader (it holds `zcu104_a17_sd.img.zip`, its checksum, the
   writers and a README).
2. Write the card:
   - **Linux:** `sudo ./a17_sd_write.sh`, pick the card from the list, type `yes`.
   - **Windows:** double-click `write_sd_windows.cmd`, allow Administrator rights, type the card's number, then `yes`.
     If Windows offers to format the card afterwards, click Cancel.
   - Any system: balenaEtcher or Rufus can write the `.zip` (no check of the result).

   The writers only offer removable/USB/SD disks and read back what they wrote (~10 minutes).
3. Card into the ZCU104, SW6 = SD, monitor/Ethernet/keyboard connected, power on. The first boot formats the user
   data and takes a few minutes; the boot animation then the launcher appear on the monitor.

### 5.2 M.2 SATA SSD

Android on the SSD, BOOT.BIN on the SD card. U-Boot picks the disk on every boot (`android.env` on the SD card's FAT
partition: `android_media=sd`, `ssd`, or empty = auto: the SSD if it has the Android partitions, else the SD card).

1. Write and boot an SD card as in 5.1 (gives U-Boot, fastboot and a working Android to start from).
2. Power off, fit the SSD in the M.2 slot, power on. A new SSD has no Android partitions, so the board boots from
   the SD card as before.
3. Find the board's IP address (`adb connect` works once you know it: router, or `ip addr show eth0` on the serial
   console), then put it into fastboot mode:
   ```
   adb connect <board ip>:5555
   adb reboot bootloader
   ```
   U-Boot takes a DHCP address and waits for fastboot over Ethernet (the ZCU104's USB ports are host only, so
   fastboot over USB is not possible).
4. On the build host (or a Linux PC with `deploy/` copied over):
   ```
   out_amd_zcu104/deploy/a17_fastboot_flash.sh -u <board ip> -m ssd -g
   ```
   `-g` creates the Android partition table on the SSD (**erases the whole SSD**), `-m ssd` writes
   `android_media=ssd`, then both slots, super, BOOT.BIN (to the SD card) are flashed and the board reboots into
   Android from the SSD. Windows: `a17_fastboot_flash.cmd -u <board ip> -m ssd -g` in `deploy\`.

Back to the SD card's Android (without erasing the SSD): `a17_fastboot_flash.sh -u <board ip> -m sd -S` (only
switches, flashes nothing). If the SSD has no bootable Android and the SD card none either, U-Boot goes into
fastboot over Ethernet by itself.

### 5.3 Updates

After a new build (`a17_7_sd_images.sh`), only the changed images, keeping user data:

- **Over Ethernet** (card/SSD stay in the board): `adb reboot bootloader`, then
  `out_amd_zcu104/deploy/a17_fastboot_flash.sh -u <board ip>` (flashes the disk U-Boot booted from; `-w` also wipes
  user data, `-n` leaves BOOT.BIN alone). The same works from the U-Boot prompt: `scsi scan; dhcp; fastboot udp`.
- **SD card in a card reader** (Linux): `sudo out_amd_zcu104/deploy/a17_sd_update.sh [-w] [/dev/sdX]
  [boot vendor_boot super bootbin | all]` (default boot, vendor_boot, super; ~2 GB instead of 12). Windows:
  `update_sd_windows.cmd` in `deploy\`. On the build host `./a17_7_sd_update.sh zcu104` (in `device/amd/scripts`)
  does `a17_7_sd_images.sh` and this in one go.

Every writer fills slots a and b with the same images, so U-Boot can fall back to b.

## 6. Using the board

- **adb** (userdebug builds): `adb connect <board ip>:5555`. To have adb early in the boot (before Android's own
  network setup): `adb shell su 0 setprop persist.vendor.debug.early_ip <board ip>/<prefix>`.
- **Serial console**: micro-USB UART connector, 115200 8N1, PS UART0 = FT4232H interface B (on Windows usually the
  lowest-numbered of the board's COM ports). U-Boot and the kernel log appear there; a root shell after boot.
- **Display**: 1280x720 by default; Settings > Display (or `cmd display set-user-preferred-display-mode 1920 1080 60.0`)
  picks any mode of the monitor. Brightness follows the Android setting if the monitor supports DDC/CI.
- **Screen recording / scrcpy** use the VCU encoder (with `zcu104_vcu`): `adb shell screenrecord /sdcard/a.mp4`,
  or `scrcpy --tcpip=<board ip>`.
- **R5 cores**: `rpu_tool` (userdebug) and the RpuDemo app; firmware in `common/shared/rpu/firmware`.

## 7. Repository layout

Products and board files at the top, everything else next to them.

| Path | What |
|---|---|
| `common/` | ZynqMP board + product common files (graphics, media, RPU, sepolicy, overlays) |
| `zcu104/` | ZCU104 device and product (`lunch zcu104-cp4a-userdebug`) |
| `vendor/amd/` | board files copied into the tree's `vendor/amd` by step 2 (kernel/dtb hookup, VCU firmware) |
| `kernel/` | kernel config fragment (`zynqmp_android.config`), added files (`files/`), patches (`patches/`) |
| `bootfw/` | U-Boot config fragment and patches, the zcu104_vcu XSA (`xsa/`) |
| `patches/<project>/` | patches on AOSP / GloDroid projects (drm_hwcomposer, Mesa, v4l2_codec2, frameworks, minigbm) |
| `scripts/` | build steps `a17_*.sh`, PL design switch `zcu104_pl.conf`, flashing (`fastboot/`), SD card tools (`sdcard/`) |

## 8. Licences

Dual-licensed (SPDX `CERN-OHL-S-2.0 OR LicenseRef-Commercial`): the CERN Open Hardware Licence Version 2 - Strongly
Reciprocal ([LICENSE](LICENSE)), free for any use, products included, as long as the complete source of those
products is published under the same licence; or a commercial licence for products whose design stays closed
([COMMERCIAL.md](COMMERCIAL.md)).

Files with a licence notice of their own keep that licence (Apache-2.0 for Android files, GPL-2.0 for kernel files), and
patches are under the licence of the project they change. Third-party binaries: the VCU
firmware (`vendor/amd/common/firmware/vcu`, Allegro DVT / AMD licence files next to it). The zcu104_vcu XSA contains
AMD IP (VCU, Zynq UltraScale+ PS configuration).
