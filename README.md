# aosp-zynqmp-devices

AOSP 17 QPR2 (Android 17) for AMD Zynq UltraScale+ MPSoC (ZynqMP) boards: device configuration, build scripts and
patches. Supported boards: **AMD ZCU104** (XCZU7EV-2), product `zcu104`, and **AMD Kria KV260** Vision AI Starter
Kit (K26 SOM, XCK26), product `kv260` (CPU only for now).

The repo manifest [d953i/mpsoc-manifest, branch `zynqmp-android17-qpr2`](https://github.com/d953i/mpsoc-manifest/tree/zynqmp-android17-qpr2)
puts this repository at `device/amd` in the AOSP tree, next to:

| Tree path | What |
|---|---|
| `vendor/amd/kernel_common` | Google's Android common kernel android17-6.18 (Android 17 accepts only 6.18 kernels) |
| `vendor/amd/kernel_prebuilts/*` | the kernel's Rust toolchain, bindgen and pahole pins |
| `vendor/amd/bootloader/*` | AMD `xilinx_v2026.2` FSBL/PMU firmware (embeddedsw), TF-A, U-Boot |
| `vendor/amd/external/*` | GloDroid's graphics stack: aospext (Mesa lima for the Mali-400 MP2 via meson), minigbm |

![AOSP 17 on the ZCU104: quick settings, Settings > About tablet, RPU Demo, HEVC 1080p30 playback in the VCU](docs/zcu104_demo.gif)

*The ZCU104 with the `zcu104_vcu` design, recorded on the board itself (`screenrecord`, 6 fps here): brightness in
quick settings, Settings > About tablet (model, Android version), RPU Demo (rpmsg ping, Cortex-R5F compute), then
Next Player playing an HEVC 1080p30 clip in the VCU decoder. The cursor is a virtual USB mouse (uinput).*

## Contents

1. [Features](#1-features)
2. [What you need](#2-what-you-need)
3. [Get the source](#3-get-the-source)
4. [Build](#4-build)
5. [Put it on the board](#5-put-it-on-the-board): [SD card](#51-sd-card), [M.2 SATA SSD](#52-m2-sata-ssd),
   [updates](#53-updates), [KV260](#54-kv260)
6. [Using the board](#6-using-the-board)
7. [Limitations](#7-limitations)
8. [Repository layout](#8-repository-layout)
9. [Licences](#9-licences)

## 1. Features

Android 17 QPR2 on Google's Android common kernel 6.18, SELinux enforcing, with the ZynqMP's hardware put to work:
video encode and decode in the VCU, display composition in the PL, the Cortex-R5F cores as an Android service.

### Supported Board/Configuration

One Android product per board; on the ZCU104 the configuration picks the PL (FPGA) design that BOOT.BIN loads and
the device tree that matches it (`ZCU104_PL` in `scripts/zcu104_pl.conf`, see [Build](#4-build)). Every ZCU104
configuration has the same Android, kernel, boot flow, R5F and EEPROM support; only the PL hardware differs. The
KV260 runs the same Android and kernel.

- **AMD ZCU104** (product `zcu104`)
  - **zcu104** (CPU only, `ZCU104_PL=` empty): supported
    - The processing system only, no bitstream: for bring-up, or as the base for your own PL design
    - Android on the A53s, Mali-400 composition
    - DisplayPort with audio and brightness
    - R5F, EEPROM, Ethernet, USB, SATA
    - No hardware video codecs (software codecs only), no PL compositor
    - Video playback: H.264 720p30 at 24 frames/s, HEVC 1080p30 at 12 frames/s (software decoders, below real time)
  - **zcu104_vcu** (`ZCU104_PL=zcu104_vcu`, the default): supported
    - Everything in this README except HDMI output and input (those are `zcu104_trd`)
    - VCU H.264 encoder and H.264/HEVC decoder in MediaCodec (zero-copy; decoder only takes contiguous buffers it
      can address)
    - PL 8-plane display compositor (RGB and YUV planes)
    - PL RGBA->NV12 converter
    - USB webcams as Android cameras (external camera HAL, SELinux enforcing)
    - Settings > About shows the loaded bitstream: "ZCU104 · Bitstream: VCU, built ..."
    - Prebuilt design included (`bootfw/xsa/zcu104_vcu.xsa`, bitstream also in `bitstreams/`); its PS setup
      (DDR4-2400) is also used by `zcu104_trd`
    - No PL pins and no PL DDR: any stock ZCU104
    - Video playback: H.264 720p30 at 30, HEVC 1080p30 at 30, H.264 1080p60 at 40 frames/s (VCU, full rate up to
      1080p30)
  - **zcu104_trd** (`ZCU104_PL=zcu104_trd`): supported, AMD's design not included (You have to download from AMD)
    - AMD's ZCU104 VCU HDMI ROI targeted reference design (TRD) 2020.2 (latest released)
    - HDMI input as an Android camera (HDMI Input app: view and record)
    - HDMI output as a second display next to DisplayPort
    - VCU H.264 encoder
    - You download the design from AMD yourself (AMD account)
    - Its HDMI cores carry an evaluation licence and **stop after about 4 hours** until the next reboot
    - Video playback: as CPU only (software decoders)
    - See [PL design `zcu104_trd`](#pl-design-zcu104_trd)
- **AMD Kria KV260** (product `kv260`)
  - **kv260** (CPU only): supported
    - The K26 SOM's processing system only, no bitstream
    - Android on the A53s (4 GB DDR4), Mali-400 composition
    - DisplayPort, Ethernet, 4 USB 3.0 host ports
    - Boot firmware in the SOM's QSPI flash (written once from Kria Ubuntu), Android on the microSD card
    - Production SOM (with eMMC) and starter-kit SOM: one image for both
    - No hardware video codecs (software codecs only), no HDMI (the KV260's HDMI port needs the PL)
    - See [Board `kv260`](#board-kv260)
  - **kv260_vcu**: coming soon (PL design with the VCU encoder and decoder)

Frames/s: the demo clips shown by Next Player on the 1280x720 screen (VCU), and how fast the software decoders
decode them (CPU only); details in [PL design `zcu104_vcu`](#pl-design-zcu104_vcu).

### Platform

| | ZCU104 | KV260 |
|---|---|---|
| **Board** | AMD/Xilinx ZCU104, XCZU7EV-2-FFVC1156: 4x Cortex-A53, 2x Cortex-R5F, Mali-400 MP2, VCU, 504K logic cells | AMD Kria KV260: K26 SOM (XCK26, the same MPSoC family with VCU, 256K logic cells) on the KV260 carrier |
| **Memory** | PS: 2 GB DDR4-2400, 64-bit (soldered down), every configuration | PS: 4 GB DDR4 on the SOM |
| **Android** | AOSP 17 QPR2 (`android17-qpr2-release`), 64-bit only, target level 202604, API 37 | the same |
| **Kernel** | ACK android17-6.18 (`gki_defconfig` + Android base config + a ZynqMP fragment), one Image, drivers built in | the same Image, the kernel's K26 + KV260 device trees |
| **Boot** | AMD `xilinx_v2026.2` FSBL, PMU firmware, TF-A, U-Boot with Android A/B slots and fastboot over Ethernet; BOOT.BIN on the SD card | the same, BOOT.BIN in the SOM's QSPI flash (Image A or B) |
| **Storage** | microSD card or M.2 SATA SSD for Android; metadata encryption + FBE v2 | microSD card for Android; metadata encryption + FBE v2 |

### Hardware support

| Hardware | Android |
|---|---|
| **DisplayPort** (PS DPSUB) | every mode in the monitor's EDID, 1280x720 by default |
| **DisplayPort audio** | the monitor's speakers are Android's audio output |
| **Monitor brightness** | brightness slider sets the monitor's luminance over DDC/CI (kernel backlight driver) |
| **GPU** | Mali-400 MP2 with Mesa lima (OpenGL ES 2.0), GloDroid's minigbm gralloc |
| **VCU encoder** | H.264 in MediaCodec, fed by the PL RGBA->NV12 converter: screen recording, scrcpy |
| **VCU decoder** | H.264 / HEVC in MediaCodec, 8-bit 4:2:0, zero-copy, bit-exact |
| **Cortex-R5F** | both cores as remoteproc, core 0 with rpmsg firmware, AIDL HAL `vendor.amd.hardware.rpu` |
| **Board EEPROM** | board serial number as the Android serial number (`adb devices`, Settings); AIDL HAL |
| **Ethernet** | GEM3 1 Gbit/s, DHCP; MAC address from the board EEPROM; adb over TCP |
| **USB 3.0 host** | keyboard, mouse, storage, UVC webcams (external camera provider) |
| **M.2 SATA** | Android on an SSD, fastboot writes it over Ethernet |
| **Serial console** | USB-UART, 115200 8N1 |
| **HDMI output** (zcu104_trd) | second display through video mixer (time limited evaluation licence) |
| **HDMI input** (zcu104_trd) | camera for apps through external camera HAL or HDMI Input app |

On the KV260 (`kv260`, CPU only): DisplayPort, GPU, Ethernet, the four USB 3.0 host ports (behind the carrier's
USB5744 hub) and the serial console as above; no VCU, no PL converter or compositor, no HDMI (the KV260's HDMI port
is driven from the PL), no M.2 SATA on the carrier.

### PL design `zcu104_vcu`

The PL design (`scripts/zcu104_pl.conf`, prebuilt `bootfw/xsa/zcu104_vcu.xsa`) uses no PL pins/no PL DDR.

- **8-plane display compositor** (DRM device `pl-compositor`, live input of the PS DisplayPort): drm_hwcomposer puts
  the Android layers on hardware planes, so the Mali-400 no longer composes the screen (wallpaper, launcher, apps and
  video on their own planes). The planes take RGB and YUV (NV12, NV16, YUYV...): the VCU decoder's frames go to the
  screen without the GPU when the video is shown at its own size (720p on a 1280x720 screen). The planes do not scale:
  a scaled video still goes through the GPU.
- **RGBA->NV12 converter** (`/dev/rgba2nv12`): turns the screen into the VCU encoder's input in under 1 ms per 720p
  frame, instead of a GPU pass per frame.
- **VCU** (Allegro DVT encoder + AMD al5d decoder), its firmware in the image.

Video decoding, CPU only (Android's software decoders on the four A53s) vs CPU + PL (the VCU), frames per second:

| Clip | CPU only: decoded | CPU + PL: decoded | CPU + PL: shown by the player |
|---|---|---|---|
| H.264 720p30 (demo clip) | 24 (below real time) | 62 | 30 (full rate) |
| HEVC 1080p30 (demo clip) | 12 (below real time) | 35 | 30 (full rate) |
| H.264 1080p60 | | | 40 |

"Decoded": `c2dec_test <clip> - <decoder>`, decoding as fast as possible, each frame copied to CPU memory (that copy
limits the VCU figures; the VCU alone decodes 1080p60 at ~175 frames/s). "Shown": frames the player put on the
screen (SurfaceFlinger), with zero-copy output. On a CPU-only image the player has only the software decoders, so
both demo clips stutter there.

### PL design `zcu104_trd`

AMD's [Zynq UltraScale+ MPSoC ZCU104 VCU HDMI ROI 2020.2](https://xilinx-wiki.atlassian.net/wiki/spaces/A/pages/1268973650/Zynq+UltraScale+MPSoC+ZCU104+VCU+HDMI+ROI+2020.2)
targeted reference design (rdf0428), the newest HDMI design AMD has published for the ZCU104, with Android drivers
for its HDMI and video IP (AMD's linux-xlnx and hdmi-modules drivers, ported to the 6.18 kernel). It uses the
board's HDMI connectors (stock ZCU104, nothing to add).

**Not included in this repository:** AMD's design is under AMD's licence and contains IP under an evaluation
licence, so everyone downloads it from AMD:

1. Download `rdf0428-zcu104-vcu-hdmi-roi-2020-2.zip` (1.5 GB) from the wiki page above ("Download zip"; AMD asks you
   to sign in with an AMD account and accept its terms).
2. From the zip copy only `rdf0428-zcu104-vcu-hdmi-roi-2020-2/pl/prebuild/zcu104_ROI_HDMI.xsa` (the Vivado hardware
   platform with its bitstream) to `device/amd/bootfw/xsa/zcu104_ROI_HDMI.xsa` (the XSA of `zcu104_vcu` is already
   there). Another place: `ZCU104_PL_XSA=<path>` in `scripts/zcu104_pl.conf`. Do not add it to git.
3. Set `ZCU104_PL=zcu104_trd` in `scripts/zcu104_pl.conf` (or as a variable) and run `a17_4` to `a17_7`, then flash
   all images ([Build](#4-build)). Without the XSA `a17_5` stops and says where to put it.

The rest of the zip is not used: `image/bootfiles/system.bit` is AMD's Vitis build with a DPU and does not match
this XSA, and the TRD's own PS settings (`psu_init`, DDR4-2133) hang this board's boot in the DDR training, so
`a17_5` takes the PS setup from the `zcu104_vcu` XSA (DDR4-2400, as every configuration here) and only the PL
clock, PS-PL port widths and PL resets from the TRD's XSA. BOOT.BIN gets the bitstream inside the TRD's XSA.

**Evaluation licence: about 4 hours of HDMI.** The TRD's HDMI 1.4/2.0 TX and RX subsystems (AMD PG235/PG236) are
built with AMD's hardware evaluation licence. AMD documents that such a core "stops transmitting HDMI Stream after
timeout", based on its AXI-Lite clock: about 4 hours at 100 MHz, which is the TRD's clock. Then the HDMI output goes
dark and the HDMI input delivers no frames; Android, DisplayPort and everything else keep running. Reboot (or power
cycle) the board for another 4 hours: the FSBL loads the bitstream again at every boot. Without the time limit you
need AMD's HDMI TX/RX subsystem licences and your own build of the design.

What you get, next to the other configurations:

| | zcu104 (CPU only) | zcu104_vcu | zcu104_trd |
|---|---|---|---|
| PL design | none | ours, included (Vivado 2025.2) | AMD's TRD 2020.2, you download it |
| Display | DisplayPort | DisplayPort | DisplayPort + **HDMI output** (a second Android display; 1280x720 60 Hz tested, the mixer layer is up to 1920 wide) |
| Display composition | Mali-400 + DPSUB | 8-plane PL compositor | Mali-400 + DPSUB (DP), video mixer (HDMI); SurfaceFlinger composes in BGRA (the mixer scans out ARGB only) |
| HDMI input | no | no | **yes**: Android camera (external camera HAL), 1920x1080 / 1280x720 / 960x540 / 640x360 at 60 or 30 frames/s (VPSS scaler), NV12; HDMI Input app: full-screen view and recording |
| VCU encoder (H.264) | no | yes, fed by the PL RGBA->NV12 converter | yes (HDMI input recording, screen recording; no PL converter) |
| VCU decoder (H.264/HEVC) | no (software) | yes | no (software decoders; not enabled in the TRD device tree yet) |
| PL clock | | 333 MHz | 100 MHz (AXI-Lite), video clocks from the HDMI PHY |
| Time limit | | | HDMI TX/RX stop after ~4 h (evaluation licence), reboot |
| Settings > About | "ZCU104 · No bitstream" | "ZCU104 · Bitstream: VCU, built ..." | "ZCU104 · Bitstream: TRD, built 2021-01-19 14:58" |
| R5F, EEPROM, Ethernet, USB, SATA, DP audio | yes | yes | yes |

Not supported with `zcu104_trd`: the TRD's ROI (region-of-interest) encoding demo and its DPU (Vitis AI), HDMI
audio (in and out), HDCP, HDR, 4K modes (not tested), the TRD's multi-scaler. The HDMI output is a second display:
Android's boot animation and lock screen stay on DisplayPort.

### Board `kv260`

The Kria KV260 Vision AI Starter Kit with Android on the K26 SOM's processing system; no PL design yet (`kv260_vcu`
with the VCU is coming soon). The same Android and kernel as the ZCU104, with these differences:

- **Boot firmware in QSPI:** the KV260 always boots from the SOM's QSPI flash (its boot mode is fixed; the boot ROM
  never reads the SD card), which holds two boot images, A and B. `a17_5_bootfw.sh kv260` builds a BOOT.BIN for
  one of them (FSBL, PMU firmware, TF-A, U-Boot for the K26 SOM, no bitstream), written once from Kria Ubuntu
  ([5.4](#54-kv260)); the other image keeps AMD's firmware as a fallback.
- **U-Boot boots Android or Ubuntu:** an Android SD card boots Android; any other card (Kria Ubuntu) boots as with
  AMD's firmware (Kria's own boot command), so the board stays usable with Ubuntu.
- **Both SOMs:** the production SOM (SM-K26, with eMMC) and the starter-kit SOM (SMK-K26, no eMMC) have their own
  device trees; vendor_boot has both and U-Boot picks the one of the SOM it runs on. The boot firmware is built for
  the production SOM by default; `KV260_SOM=smk ./a17_5_bootfw.sh kv260` for the starter-kit SOM.
- **Android on the microSD card only** (the carrier has no M.2 SATA; the production SOM's eMMC is not used).
- **Settings > About** shows "KV260 · No bitstream".

### Apps and tools in the image

| What | |
|---|---|
| **Video demo** | [Next Player](https://github.com/anilbeesetti/nextplayer) and two Big Buck Bunny clips with sound (H.264 720p30, HEVC 1080p30) in `Movies/Demo`, decoded by the VCU |
| **Google Chrome** | optional: preinstalled when you give the build its APK (`CHROME_APK=`, see below); not included, Google does not allow redistributing it |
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
- AMD Vitis 2025.2 installed at `/tools/2025.2` (the boot firmware needs its MicroBlaze/Arm toolchains and
  bootgen; another path: `ToolsPath=/path/to/2025.2/Vitis`). Vitis Embedded Development is enough; Vivado is only
  needed to rebuild the PL design.
- sudo rights (the host setup installs packages).

**Board: ZCU104**
- AMD ZCU104 (rev C or 1.x) with its 12 V supply.
- microSD card, 16 GB or more (always needed: it holds BOOT.BIN).
- DisplayPort monitor, Ethernet with DHCP, USB keyboard/mouse (a hub for more than one device).
- Optional: M.2 SATA SSD (Android runs faster from it; the board's M.2 slot is SATA only).
- Optional: micro-USB cable to the board's USB-UART for the serial console.

**Board: KV260**
- AMD Kria KV260 Vision AI Starter Kit with its 12 V supply.
- microSD card for Android, 16 GB or more.
- A Kria Ubuntu SD card (AMD's Ubuntu 22.04 or 24.04 image for the KV260) to write the boot firmware once.
- DisplayPort monitor, Ethernet with DHCP, USB keyboard/mouse.
- Optional: micro-USB cable to the carrier's JTAG/UART connector for the serial console.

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
./a17_5_bootfw.sh zcu104
./a17_6_build.sh zcu104
./a17_7_sd_images.sh zcu104
```

For the KV260 the same steps with the target `kv260` (`a17_1` and `a17_3` once for both boards):

```
./a17_4_kernel.sh kv260
./a17_5_bootfw.sh kv260
./a17_6_build.sh kv260
./a17_7_sd_images.sh kv260
```

Results then in `vendor/amd/kv260/...` and `out_amd_kv260/` (`kv260_a17_sd.img.zip`; `deploy/BOOT.BIN` is the QSPI
boot firmware, [5.4](#54-kv260)).

| Step | Time | Result |
|------|------|--------|
| `a17_1_host_setup.sh` | 2 min, once | apt packages, repo >= 2.74, Python venv `.venv` (meson, ninja, mako) |
| `a17_3_prep_device.sh` | 5 min | `vendor/amd` board files, GloDroid + our patches applied |
| `a17_4_kernel.sh` | 10 min | kernel `Image` + device tree in `vendor/amd/zcu104/kernel` |
| `a17_5_bootfw.sh` | 5 min | `vendor/amd/zcu104/bootfw/BOOT.BIN` (FSBL, PMU firmware, TF-A, U-Boot, PL bitstream) |
| `a17_6_build.sh` | ~2 h first time | Android images in `out_amd_zcu104/target/product/zcu104` |
| `a17_7_sd_images.sh` | 10 min | `out_amd_zcu104/deploy/` (images + flash scripts), `out_amd_zcu104/sdcard/` (SD card package) |

Each step prints its progress, keeps a log in `out_amd_zcu104/` and stops with a message when something fails.
`a17_3` and `a17_4` can be run again any time: they reset the projects they patch and apply everything again.

Options (environment variables, e.g. `JOBS=8 ./a17_6_build.sh zcu104`):
- `JOBS=<n>`: parallel jobs (kernel default 4, AOSP build default all cores).
- `ToolsPath=<Vitis 2025.2 folder>` for `a17_5` (default `/tools/2025.2/Vitis`).
- `CHROME_APK=<path>` for `a17_3`: Google Chrome preinstalled in the image, from an arm64 standalone APK you
  downloaded yourself (`common/shared/apps/google_chrome/README.md` says which one and how to check it).
- Configuration ([Supported Board/Configuration](#supported-boardconfiguration)): `ZCU104_PL` in `zcu104_pl.conf` in this
  folder (empty for CPU only, `zcu104_vcu`, the default, or `zcu104_trd` with AMD's XSA, see
  [PL design `zcu104_trd`](#pl-design-zcu104_trd)), or as a variable (`ZCU104_PL= ./a17_4_kernel.sh zcu104`,
  the same for `a17_5`; `a17_5` also takes it as its second argument: `./a17_5_bootfw.sh zcu104 zcu104_trd`, `none`
  for CPU only). After changing it run `a17_4` to `a17_7` again and flash **all** images: BOOT.BIN (bitstream) and
  the device tree must match, the PL nodes hang the bus without the bitstream.

## 5. Put it on the board

Sections 5.1 to 5.3 are for the ZCU104, 5.4 for the KV260.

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

### 5.4 KV260

The KV260 boots from the SOM's QSPI flash, so its boot firmware (`out_amd_kv260/deploy/BOOT.BIN`) goes there once;
Android itself goes on a microSD card. After that only the card changes; write the boot firmware again only when
`a17_5_bootfw.sh kv260` changed it.

**1. Boot firmware into QSPI** (once), with AMD's tool from Kria Ubuntu:

1. Boot the KV260 from your Kria Ubuntu card (AMD's firmware), copy `BOOT.BIN` to it (scp, USB stick).
2. Write it to the QSPI image that is not running, and check:
   ```
   sudo xmutil bootfw_update -i BOOT.BIN
   sudo xmutil bootfw_status
   ```
   `bootfw_status` shows the image just written as "Requested Boot Image" and its "Revision Info"
   (`kv260-aosp17-sm-v...`). The other image keeps AMD's firmware.
3. Reboot with the Ubuntu card still in: the new firmware boots Ubuntu (an Ubuntu card boots as before). Then mark
   the new image as good, so the board keeps booting it:
   ```
   sudo xmutil bootfw_update -v
   ```
   Without this step the next reboot falls back to AMD's firmware in the other image (AMD's A/B safety for boot
   firmware updates), which cannot boot the Android card.

AMD's firmware back: the same commands with AMD's BOOT.BIN for the KV260, or AMD's Boot Image Recovery Tool (hold
the carrier's firmware update button while powering on, then a web page over Ethernet), as described in AMD's Kria
documentation.

**2. Android on a microSD card**, as in [5.1](#51-sd-card) with `out_amd_kv260/sdcard/` (`kv260_a17_sd.img.zip`).
Card into the KV260, monitor/Ethernet/keyboard connected, power on: U-Boot finds Android on the card and boots it
(the first boot formats the user data and takes a few minutes).

**Updates** over Ethernet as on the ZCU104 ([5.3](#53-updates)): `adb reboot bootloader`, then
`out_amd_kv260/deploy/a17_fastboot_flash.sh -u <board ip>`. It writes the SD card's Android partitions only (no
`-m`, `-g`, `-S`: no SSD on the KV260) and never the QSPI boot firmware. `a17_sd_update.sh` / `./a17_7_sd_update.sh
kv260` update a card in a card reader.

## 6. Using the board

- **adb** (userdebug builds): `adb connect <board ip>:5555`. To have adb early in the boot (before Android's own
  network setup): `adb shell su 0 setprop persist.vendor.debug.early_ip <board ip>/<prefix>`.
- **Serial console**: micro-USB UART connector, 115200 8N1, PS UART0 = FT4232H interface B (on Windows usually the
  lowest-numbered of the board's COM ports). U-Boot and the kernel log appear there; a root shell after boot.
  KV260: the carrier's micro-USB JTAG/UART connector (PS UART1), 115200 8N1.
- **Display**: 1280x720 by default; Settings > Display (or `cmd display set-user-preferred-display-mode 1920 1080 60.0`)
  picks any mode of the monitor. Brightness follows the Android setting if the monitor supports DDC/CI.
- **Screen recording / scrcpy** use the VCU encoder (with `zcu104_vcu`): `adb shell screenrecord /sdcard/a.mp4`,
  or `scrcpy --tcpip=<board ip>`.
- **R5 cores**: `rpu_tool` (userdebug) and the RpuDemo app; firmware in `common/shared/rpu/firmware`.

## 7. Limitations

- **No USB device mode:** the ZCU104's USB 3.0 port is wired as a host only (the same on the Kria KV260), so the
  board cannot be a USB device for a PC: adb and fastboot run over Ethernet (`adb connect <board ip>:5555`, fastboot
  over UDP in U-Boot), not over a USB cable. A Wi-Fi dongle on a USB host port could carry adb too, but the image has
  no Wi-Fi support yet (USB Wi-Fi drivers, Android Wi-Fi HAL).
- **No Wi-Fi, Bluetooth or cellular** on the board itself; Ethernet is the only network.
- **GPU:** the Mali-400 MP2 supports OpenGL ES 2.0 only (no ES 3.x, no Vulkan). Apps that need more fall back to
  software rendering (WebView, Chrome) or do not start.
- **Boot:** the ZynqMP boot ROM cannot boot from SATA: BOOT.BIN is always on the microSD card, also when Android
  runs from the SSD. The SD card runs at 50 MHz (3.3 V, ~22 MB/s): Android is noticeably faster from the SSD.
- **VCU decoder:** 8-bit 4:2:0 only (no 10-bit), no resolution change within a stream. 1080p60 is shown at ~40
  frames/s on the 1280x720 screen (the Mali-400 scaling the NV12 frames is the likely limit). Zero-copy is chosen
  per stream: a player that changes its output surface during playback, or hands over buffers the VCU cannot use
  later in a stream, ends that stream's decoding instead of falling back to the copy. The kernel driver does not
  yet reject non-contiguous buffers (Android's gralloc buffers are contiguous, so players are not affected).
- **VCU encoder:** H.264 only in Android (no HEVC encoder component yet).
- **Kernel:** Google's Android common kernel with the ZynqMP drivers built in, one Image, no loadable modules: not
  a GKI build (ZynqMP has no GKI support), so vendor kernel modules cannot be added without rebuilding the kernel.
- **Board EEPROM:** writing the free area (from 0x100) through the HAL is not tested yet; without a board EEPROM
  the serial number comes from the device DNA (also not tested yet, the ZCU104 has an EEPROM).
- **Updates:** A/B slots with fastboot, no OTA updates (no Virtual A/B).
- **Build host:** the AOSP build needs ~4 GB of RAM per job: with 64 GB use `JOBS=14` or fewer, more jobs run out
  of memory.
- **KV260:** CPU only for now (no PL design: no VCU, no HDMI; `kv260_vcu` is coming soon). The boot firmware
  goes into QSPI from Kria Ubuntu ([5.4](#54-kv260)); Android runs from the microSD card only.
- **zcu104_trd:** AMD's design is not included (download it from AMD); its HDMI cores stop after about 4 hours
  (evaluation licence, reboot to restart them); no VCU decoder, no HDMI audio. See
  [PL design `zcu104_trd`](#pl-design-zcu104_trd).
- **userdebug builds:** this is a development image (adb root, test tools in the image, SELinux enforcing), not a
  hardened release.
## 8. Repository layout

Products and board files at the top, everything else next to them.

| Path | What |
|---|---|
| `common/` | ZynqMP board + product common files (graphics, media, RPU, sepolicy, overlays) |
| `zcu104/` | ZCU104 device and product (`lunch zcu104-cp4a-userdebug`) |
| `kv260/` | KV260 device and product (`lunch kv260-cp4a-userdebug`) |
| `vendor/amd/` | board files copied into the tree's `vendor/amd` by step 2 (kernel/dtb hookup, VCU firmware) |
| `kernel/` | kernel config fragment (`zynqmp_android.config`), added files (`files/`), patches (`patches/`) |
| `bootfw/` | U-Boot config fragment and patches, the board parts of `a17_5` (`zcu104/`, `kv260/`), the zcu104_vcu XSA (`xsa/`; AMD's TRD XSA goes there too, you add it) |
| `bitstreams/` | prebuilt bitstreams (`zcu104_vcu.bit`, the same as in the XSA): the one BOOT.BIN gets by default |
| `patches/<project>/` | patches on AOSP / GloDroid projects (drm_hwcomposer, Mesa, v4l2_codec2, frameworks, minigbm) |
| `scripts/` | build steps `a17_*.sh`, PL design switch `zcu104_pl.conf`, flashing (`fastboot/`), SD card tools (`sdcard/`) |
| `docs/` | the demo GIF at the top of this README |

## 9. Licences

Dual-licensed (SPDX `CERN-OHL-S-2.0 OR LicenseRef-Commercial`): the CERN Open Hardware Licence Version 2 - Strongly
Reciprocal ([LICENSE](LICENSE)), free for any use, products included, as long as the complete source of those
products is published under the same licence; or a commercial licence for products whose design stays closed
([COMMERCIAL.md](COMMERCIAL.md)).

Files with a licence notice of their own keep that licence (Apache-2.0 for Android files, GPL-2.0 for kernel files), and
patches are under the licence of the project they change. Third-party binaries: the VCU
firmware (`vendor/amd/common/firmware/vcu`, Allegro DVT / AMD licence files next to it). The zcu104_vcu XSA contains
AMD IP (VCU, Zynq UltraScale+ PS configuration). AMD's TRD (`zcu104_trd`) is not part of this repository: it stays
under AMD's licence, and its HDMI subsystems under AMD's evaluation licence. The kernel drivers for its IP
(`kernel/files`, from AMD's linux-xlnx and hdmi-modules) keep their GPL-2.0 notices.
