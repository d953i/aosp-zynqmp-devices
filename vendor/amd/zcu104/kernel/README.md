# vendor/amd/zcu104/kernel

Kernel prebuilts for the ZCU104, filled in by `device/amd/scripts/a17_4_kernel.sh`, not stored in git:

| File | From |
|---|---|
| `Image`, `Image.lz4` | Android common kernel android17-6.18 + `device/amd/kernel` (config fragment, files, patches) |
| `dtb/generic/zynqmp-zcu104-revC.dtb` | the ZCU104 device tree of the PL design in `scripts/zcu104_pl.conf`: the kernel's own (no PL) or `zynqmp-zcu104-revC-vcu.dtb` (`ZCU104_PL=zcu104_vcu`), installed under this name |
| `pl.mk` | `AMD_ZCU104_PL := <design>` for the Android build (Codec2 V4L2 service with the VCU) |
| `modules/*.ko` | optional, loaded from the vendor ramdisk (everything needed for boot is built in) |

The DTBs need the Mali-400 node lima binds to (`arm,mali-400`, from zynqmp.dtsi).
`BoardConfigVendor.mk` builds without boot.img / vendor_boot.img while `Image` is missing.
