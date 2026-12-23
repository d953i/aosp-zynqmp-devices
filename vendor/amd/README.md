# vendor/amd (AOSP 17, AMD ZynqMP boards)

`device/amd/scripts/a17_3_prep_device.sh` copies this folder into the tree's `vendor/amd`, next to the projects
the manifest puts there. Everything board-specific that is not device configuration:

| Path | Content | Source |
|---|---|---|
| `zcu104/BoardConfigVendor.mk`, `zcu104/zcu104-vendor.mk` | kernel / dtb hookup | this folder |
| `zcu104/kernel/` | `Image`, `Image.lz4`, `dtb/generic/`, `pl.mk`, `modules/` | `a17_4_kernel.sh` (not in git) |
| `zcu104/bootfw/BOOT.BIN` | FSBL + PMU firmware + TF-A + U-Boot (+ the bitstream with `ZCU104_PL=zcu104_vcu`) | `a17_5_bootfw.sh zcu104` (not in git) |
| `kv260/BoardConfigVendor.mk`, `kv260/kv260-vendor.mk` | kernel / dtb hookup | this folder |
| `kv260/kernel/` | `Image`, `Image.lz4`, `dtb/` (both K26 SOMs on the KV260 carrier), `pl.mk`, see its README | `a17_4_kernel.sh kv260` (not in git) |
| `kv260/bootfw/BOOT.BIN` | QSPI boot firmware: FSBL + PMU firmware + TF-A + U-Boot, no bitstream | `a17_5_bootfw.sh kv260` (not in git) |
| `kv260/bootfw/pl/` | the PL design for the SD card (`pl.bin`, `pl.scr`; `KV260_PL=kv260_plc`) | `a17_5_bootfw.sh kv260` (not in git) |
| `kv260/firmware/` | AP1302 camera ISP firmware for the AR1335 on J7 (ON Semiconductor), see its LICENSE.txt | [Xilinx/ap1302-firmware](https://github.com/Xilinx/ap1302-firmware) |
| `common/firmware/vcu/` | ZynqMP VCU firmware: encoder (Allegro DVT v2019.2, for the allegro-dvt driver) and decoder (AMD vcu-firmware), see its README | AMD |
| `kernel_common` | Android common kernel android17-6.18 + `device/amd/kernel` files and patches (`.find-ignore`) | manifest + `a17_4_kernel.sh` |
| `kernel_prebuilts/{rust-toolchain,clang-tools,build-tools}` | the kernel's Rust toolchain, bindgen, pahole (`.find-ignore`) | manifest |
| `bootloader/{embeddedsw,arm-trusted-firmware,u-boot-xlnx}` | AMD `xilinx_v2026.2` sources of BOOT.BIN (`.find-ignore`) | manifest |
| `external/aospext` | GloDroid aospext: meson builds of Mesa and minigbm inside the AOSP build | manifest |
| `external/minigbm` | AOSP minigbm at GloDroid's pin + GloDroid patches (gbm_mesa backend) | manifest + `a17_3_prep_device.sh` |
| `external/glodroid-pinephone` | GloDroid's PinePhone port, source of the minigbm/Mesa patches only (`.find-ignore`) | manifest |

`.find-ignore` makes Soong's file scan skip a folder (sources built outside Soong). Each target has one out dir at
the top of the tree, `out_amd_<target>` (e.g. `out_amd_zcu104`): the AOSP build output plus the scripts' `kernel/`,
`bootfw/`, `deploy/`, `sdcard/` and `a17_*.log`.

Device configuration is in `device/amd/common` (ZynqMP), `device/amd/zcu104` (product `zcu104`) and
`device/amd/kv260` (product `kv260`).
