# vendor/amd/kv260/kernel

Kernel prebuilts for the KV260 AOSP 17 product, written by `a17_4_kernel.sh kv260` (not stored in git):

| File | From |
|---|---|
| `Image`, `Image.lz4` | Google's Android common kernel android17-6.18 (`vendor/amd/kernel_common`) with `gki_defconfig` + the ZynqMP fragment (same kernel as the ZCU104) |
| `dtb/zynqmp-sm-k26-revA-sck-kv-g-revB.dtb` | the kernel's combined DTB: production SOM `zynqmp-sm-k26-revA.dts` (with eMMC) + KV260 carrier `zynqmp-sck-kv-g-revB.dtso` |
| `dtb/zynqmp-smk-k26-revA-sck-kv-g-revB.dtb` | the same for the starter-kit SOM (no eMMC) |
| `modules/*.ko` | optional, loaded from the vendor ramdisk (none: the drivers are built in) |

Both DTBs go into vendor_boot in name order (0 = production SOM, 1 = starter-kit SOM); U-Boot picks the one of the
SOM it runs on. The SOM DTS already has the Mali-400 node lima binds to (`arm,mali-400`) and the carrier overlay
enables `zynqmp_dpsub` (PS DisplayPort): no PL design is needed for Android. `BoardConfigVendor.mk` builds without
boot.img / vendor_boot.img while `Image` is missing.
