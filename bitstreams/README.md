# Prebuilt bitstreams

| File | Design | Size | sha256 |
|---|---|---|---|
| `zcu104_vcu.bit` | zcu104_vcu (configuration `zcu104_vcu`): VCU, 8-plane PL display compositor, RGBA->NV12 converter, 333 MHz PL, no PL pins, no PL DDR | 7,793,809 bytes | `1d4b8ba2c09b738a59f1a6fb15217b411416626488cc684b28446d34d6775bc8` |

Built with Vivado 2025.2 for the XCZU7EV-2-FFVC1156 of the ZCU104; timing met. It is the same bitstream as the
one inside `bootfw/xsa/zcu104_vcu.xsa` (the release checks that).

The build uses it by default: `a17_5_bootfw_zcu104.sh` puts `bitstreams/<ZCU104_PL>.bit` into BOOT.BIN (the FSBL
loads it at power-on) and takes only psu_init from the XSA; without a file here it takes the XSA's bitstream, and
`ZCU104_PL_BIT=<file>` picks another one (it warns when that is not the XSA's: psu_init must come from the same
build). For loading the design over JTAG without Android: the Vivado Hardware Manager or xsdb
(`connect; targets -set -filter {name =~ "PL"}; fpga zcu104_vcu.bit`).

No bitstream here for `zcu104_trd` (AMD's VCU HDMI ROI TRD): AMD's design may not be redistributed. You download
it from AMD and put its XSA (`pl/prebuild/zcu104_ROI_HDMI.xsa` of `rdf0428-zcu104-vcu-hdmi-roi-2020-2.zip`) into
`bootfw/xsa/`; `a17_5_bootfw_zcu104.sh` takes the bitstream from that XSA (README.md, "PL design zcu104_trd"). The
zip's `image/bootfiles/system.bit` is a different build (with AMD's DPU): do not copy it here as `zcu104_trd.bit`.

A bitstream and the device tree go together: an Android image built for `zcu104_vcu` needs this design in the PL
(its device tree has the PL nodes, which hang the bus without it), and a CPU-only image must not load it.
