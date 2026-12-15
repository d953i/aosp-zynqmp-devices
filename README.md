# aosp-zynqmp-devices

AOSP 17 QPR2 (Android 17) device configuration, build scripts and patches for AMD Zynq UltraScale+ MPSoC
(ZynqMP) boards. Supported board: **AMD ZCU104** (XCZU7EV-2).

The repo manifest [d953i/mpsoc-manifest, branch `zynqmp-android17-qpr2`](https://github.com/d953i/mpsoc-manifest/tree/zynqmp-android17-qpr2)
puts this repository at `device/amd` of the AOSP tree, next to:

| Tree path | What |
|---|---|
| `vendor/amd/kernel_common` | Google's Android common kernel android17-6.18 |
| `vendor/amd/kernel_prebuilts/*` | the kernel's Rust toolchain, bindgen and pahole pins |
| `vendor/amd/bootloader/*` | AMD `xilinx_v2026.2` FSBL/PMU firmware (embeddedsw), TF-A, U-Boot |
| `vendor/amd/external/*` | GloDroid's graphics stack: aospext (Mesa lima for the Mali-400 MP2 via meson), minigbm |

## Features

- Android 17 on the PS: 4x Cortex-A53 at 1333 MHz, Mali-400 MP2 (Mesa lima), DisplayPort (monitor modes from EDID,
  1280x720 by default), DisplayPort audio, monitor brightness over DDC/CI, Ethernet (adb over TCP), USB 3.0 host
  (keyboard, mouse, webcams), R5 cores as remoteproc with an AIDL HAL (`vendor.amd.hardware.rpu`).
- Boots from the SD card or the M.2 SATA SSD (A/B slots, U-Boot Android bootmeth), fastboot over Ethernet.
- With the PL design `zcu104_vcu` (`scripts/zcu104_pl.conf`, prebuilt `bootfw/xsa/zcu104_vcu.xsa`, no PL pins, any
  stock ZCU104):
  - VCU H.264/HEVC encoder (Codec2 V4L2 service): screen recording, scrcpy;
  - RGBA->NV12 converter in the PL for the encoder input (`/dev/rgba2nv12`);
  - 8-plane PL display compositor (DRM device `pl-compositor`): drm_hwcomposer puts the Android layers on hardware
    planes instead of composing them on the Mali-400.

## Layout

Products and board files at the top, everything else next to them.

| Path | What |
|---|---|
| `common/` | ZynqMP board + product common files (graphics, media, RPU, sepolicy, overlays) |
| `zcu104/` | ZCU104 device and product (`lunch zcu104-cp4a-userdebug`) |
| `vendor/amd/` | board files copied into the tree's `vendor/amd` (kernel/dtb hookup, VCU firmware, `.find-ignore` markers) |
| `kernel/` | kernel config fragment (`zynqmp_android.config`), added files (`files/`), patches (`patches/`) |
| `bootfw/` | U-Boot config fragment and patches, the zcu104_vcu XSA |
| `patches/<project>/` | patches on AOSP / GloDroid projects (drm_hwcomposer, Mesa, v4l2_codec2, frameworks, minigbm) |
| `scripts/` | build steps `a17_*.sh`, PL design switch `zcu104_pl.conf`, flashing (`fastboot/`) and SD card tools (`sdcard/`) |

## Build

Host: Ubuntu 24.04, ~400 GB free disk, 32 GB+ RAM. AMD Vivado/Vitis 2025.2 (for the boot firmware toolchains and
bootgen, default `/tools/2025.2/Vivado`, `ToolsPath=` to change).

```
mkdir -p ~/bin
curl -sSf https://storage.googleapis.com/git-repo-downloads/repo > ~/bin/repo
chmod a+x ~/bin/repo
export PATH=~/bin:$PATH
mkdir ~/aosp17_zynqmp && cd ~/aosp17_zynqmp
repo init -u https://github.com/d953i/mpsoc-manifest -b zynqmp-android17-qpr2 --depth=1
repo sync -c -j6 --no-tags --no-clone-bundle
```

Then the steps, in order (they work from any folder and find the tree themselves):

```
cd ~/aosp17_zynqmp/device/amd/scripts
./a17_1_host_setup.sh
./a17_3_prep_device.sh
./a17_4_kernel.sh zcu104
./a17_5_bootfw_zcu104.sh zcu104
./a17_6_build.sh zcu104
./a17_7_sd_images.sh zcu104
```

| Step | Result |
|------|--------|
| `a17_1_host_setup.sh` | apt packages, repo >= 2.74, Python venv `.venv` (meson, ninja, mako) |
| `a17_3_prep_device.sh` | `vendor/amd` files, GloDroid + our patches applied |
| `a17_4_kernel.sh` | kernel Image + dtb in `vendor/amd/zcu104/kernel` |
| `a17_5_bootfw_zcu104.sh` | `vendor/amd/zcu104/bootfw/BOOT.BIN` |
| `a17_6_build.sh` | AOSP build in `out_amd_zcu104` (~2 h the first time) |
| `a17_7_sd_images.sh` | `out_amd_zcu104/deploy` (images, flash scripts), `out_amd_zcu104/sdcard` (SD card package) |

The steps print their progress, stop with a message when something fails and keep a log in `out_amd_zcu104`.
After changing `zcu104_pl.conf` (same folder) run `a17_4` to `a17_7` again and flash all images (BOOT.BIN and the
device tree must match).

## Flash

- **SD card** (16 GB+): write `out_amd_zcu104/sdcard/zcu104_a17_sd.img.zip` with the package's writer
  (`sudo ./a17_sd_write.sh` on Linux, `write_sd_windows.cmd` on Windows; see the package README). Board boot mode
  switch SW6 = SD.
- **Updates over Ethernet**: `adb reboot bootloader` (U-Boot takes a DHCP address and prints
  `fastboot -s udp:<ip>`), then `out_amd_zcu104/deploy/a17_fastboot_flash.sh -u <ip>` (Linux) or
  `a17_fastboot_flash.cmd -u <ip>` (Windows).

Console: ZCU104 USB-UART (FT4232H interface B), 115200 8N1. adb: `adb connect <board ip>:5555` (userdebug).

## Licences

Dual-licensed (SPDX `CERN-OHL-S-2.0 OR LicenseRef-Commercial`): the CERN Open Hardware Licence Version 2 - Strongly
Reciprocal ([LICENSE](LICENSE)), free for any use, products included, as long as the complete source of those
products is published under the same licence; or a commercial licence for products whose design stays closed
([COMMERCIAL.md](COMMERCIAL.md)).

Files with a licence notice of their own keep that licence (Apache-2.0 for Android files, GPL-2.0 for kernel files), and
patches are under the licence of the project they change.

Third-party binaries:
VCU firmware (`vendor/amd/common/firmware/vcu`, Allegro DVT / AMD licence files next to them). The zcu104_vcu XSA
contains AMD IP (VCU, Zynq UltraScale+ PS configuration).
