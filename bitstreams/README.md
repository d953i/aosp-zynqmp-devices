# Prebuilt bitstreams

| File | Design | Size | sha256 |
|---|---|---|---|
| `zcu104_vcu.bit` | zcu104_vcu (configuration `zcu104_vcu`): VCU, 8-plane PL display compositor (2026-12-21: every plane also takes NV12 / NV16 / YUYV-family YUV; 2026-12-26: a bilinear scaler shared by the planes), RGBA->NV12 converter, 333 MHz PL, no PL pins, no PL DDR; WNS +0.168 ns | 7,477,317 bytes | `7a7987f18831e9f9e63f4776da1b308bf2e36ac5ec2990a956f04ca82bdda421` |

Built with Vivado 2025.2 for the XCZU7EV-2-FFVC1156 of the ZCU104; timing met. It is the same bitstream as the
one inside `bootfw/xsa/zcu104_vcu.xsa` (the release checks that).

The build uses it by default: `a17_5_bootfw.sh` puts `bitstreams/<ZCU104_PL>.bit` into BOOT.BIN (the FSBL
loads it at power-on) and takes only psu_init from the XSA; without a file here it takes the XSA's bitstream, and
`ZCU104_PL_BIT=<file>` picks another one (it warns when that is not the XSA's: psu_init must come from the same
build). For loading the design over JTAG without Android: the Vivado Hardware Manager or xsdb
(`connect; targets -set -filter {name =~ "PL"}; fpga zcu104_vcu.bit`).

No bitstream here for `zcu104_trd` (AMD's VCU HDMI ROI TRD): AMD's design may not be redistributed. You download
it from AMD and put its XSA (`pl/prebuild/zcu104_ROI_HDMI.xsa` of `rdf0428-zcu104-vcu-hdmi-roi-2020-2.zip`) into
`bootfw/xsa/`; `a17_5_bootfw.sh` takes the bitstream from that XSA (README.md, "PL design zcu104_trd"). The
zip's `image/bootfiles/system.bit` is a different build (with AMD's DPU): do not copy it here as `zcu104_trd.bit`.

KV260: no `.bit` file here. The bitstream of the configuration `kv260_plc` is in its XSA,
`bootfw/xsa/kv260_plc.xsa` (VCU, three camera pipelines, 5-plane display compositor, RGBA->NV12 converter; Vivado
2025.2, XCK26-SFVC784-2LV-C, timing met). `a17_5_bootfw.sh kv260` makes `pl.bin` + `pl.scr` from it for the SD card's
FAT partition, and the QSPI U-Boot loads them before Android starts (`scripts/kv260_pl.conf`).

A bitstream and the device tree go together: an Android image built for `zcu104_vcu` needs this design in the PL
(its device tree has the PL nodes, which hang the bus without it), and a CPU-only image must not load it.
