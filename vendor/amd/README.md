# vendor/amd (AOSP 17, AMD ZynqMP boards)

`device/amd/scripts/a17_3_prep_device.sh` copies this folder into the tree's `vendor/amd`, next to the projects
the manifest puts there. Everything board-specific that is not device configuration:

| Path | Content | Source |
|---|---|---|
| `zcu104/BoardConfigVendor.mk`, `zcu104/zcu104-vendor.mk` | kernel / dtb hookup | this folder |
| `zcu104/kernel/` | `Image`, `Image.lz4`, `dtb/generic/`, `pl.mk`, `modules/` | `a17_4_kernel.sh` (not in git) |
| `zcu104/bootfw/BOOT.BIN` | FSBL + PMU firmware + TF-A + U-Boot (+ the bitstream with `ZCU104_PL=zcu104_vcu`) | `a17_5_bootfw_zcu104.sh` (not in git) |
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

Device configuration is in `device/amd/common` (ZynqMP) and `device/amd/zcu104` (product `zcu104`).
