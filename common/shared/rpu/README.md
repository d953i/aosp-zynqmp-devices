# RPU (Cortex-R5F) on AOSP 17: remoteproc, rpmsg and the vendor.amd.hardware.rpu HAL

The ZynqMP's two Cortex-R5F cores run as Linux remoteproc instances in split mode. Core 0 runs the RPU
service firmware and talks to Android over rpmsg. Core 1 is available to remoteproc but has no firmware yet.

| Layer | Where | What |
|---|---|---|
| Kernel config | `kernel/zynqmp_android.config` | `XLNX_R5_REMOTEPROC`, `RPMSG_VIRTIO`, `RPMSG_NS`, `RPMSG_CTRL` (gki has `REMOTEPROC`, `RPMSG_CHAR`, `ZYNQMP_IPI_MBOX`) |
| Device tree | `kernel/patches/0018-arm64-dts-zcu104-rpu-split-rpmsg.patch` | `rproc_split` on, lockstep off; core 0: vrings 0x3ed40000/0x3ed44000, buffer pool 0x3ed48000 (1 MB), IPI channel 7 <-> RPU0 |
| Firmware | `firmware/` -> `/vendor/firmware/zcu104_rpu0.elf` | bare metal, OpenAMP: announces `rpmsg-raw`, answers `info`, echoes everything else |
| HAL | `aidl/`, `Rpu.cpp`, `service.cpp` | `vendor.amd.hardware.rpu.IRpu/default`: core count, state, start/stop, `transact()` |
| Test client | `rpu_tool.cpp` | `su 0 rpu_tool status / start / stop / info / send / ping` |

Memory map of core 0 (AMD's OpenAMP defaults, the same on both sides):

| Range | Use |
|---|---|
| R5 TCM 0x0 (64 KB ATCM) | vectors, data, heap, stack |
| 0x3ed00000 (256 KB, `rproc_0_fw_image` in zynqmp.dtsi) | code; resource table at 0x3ed20000 |
| 0x3ed40000 / 0x3ed44000 (16 KB each) | vring 0 / vring 1 |
| 0x3ed48000 (1 MB) | rpmsg buffers (`vdev0buffer`, shared-dma-pool) |
| IPI | R5 side: channel 1 (0xff310000, IRQ 65), notifies channel 7 (mask 0x01000000); Linux side: channel 7 (GIC SPI 29) |

## Boot flow

1. The kernel probes `remoteproc0` (core 0) and `remoteproc1` (core 1), both offline.
2. `vendor.amd.hardware.rpu-service` starts, and `ro.vendor.rpu.autostart=0` makes it load `ro.vendor.rpu.core0.firmware`.
3. The R5 announces `rpmsg-raw`, and `rpmsg_char` creates `/dev/rpmsg0` (ueventd: system:system 0660).
4. `transact()` writes a message to `/dev/rpmsg0` and returns the R5's reply.

## Firmware build (Windows, Vitis 2025.2)

```powershell
C:\AMDDesignTools\2025.2\Vitis\bin\vitis.bat -s vitis_platform.py <workspace> <ZCU104 PS xsa>
pwsh -File build.ps1 -Bsp <workspace>\zcu104_r5_plat\psu_cortexr5_0\standalone_r5_0\bsp
```

KV260 (2026-12-18): `pwsh -File build.ps1 -Board kv260` writes `firmware/kv260_rpu0.elf` from the same BSP (the
RPU, GIC, IPI and TCM are the same in the K26): the same firmware linked with `--wrap=outbyte` to a no-op
(`RPU_NO_UART`, `helper.c`), since the BSP's stdout is PS UART0, which is off on the KV260. The product `kv260` does
not use it yet (its device tree has no R5 nodes); a board selects its firmware with `AMD_RPU_FIRMWARE` in `device.mk`.

`build.ps1` writes `firmware/zcu104_rpu0.elf` (debug info stripped). The unstripped ELF and the map stay in
`firmware/out/`. The sources are AMD's `openamp_echo_test` platform files (`platform_info.*`, `rsc_table.*`,
`zynqmp_r5_a53_rproc.c`, `helper.c`, `lscript.ld`) plus `rpu_service.c`. Vitis' app template itself fails here: its
lopper step needs OpenAMP nodes in the system device tree.

## Test on the board

```
adb shell su 0 rpu_tool status
adb shell su 0 rpu_tool info 0
adb shell su 0 rpu_tool ping 0 1000 64
```

Without the HAL, using sysfs directly:

```
echo zcu104_rpu0.elf > /sys/class/remoteproc/remoteproc0/firmware
echo start > /sys/class/remoteproc/remoteproc0/state
```
