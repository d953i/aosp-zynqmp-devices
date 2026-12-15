# AMD ZynqMP VCU decoder driver (al5d)

`common/`, `al5d/`, `include/` and `LICENSE.md` are AMD's sources from
https://github.com/Xilinx/vcu-modules master (fbe150d 2026-10-06, `microblaze/`; "compatible with 6.18" since 2026-01-22),
unmodified, GPL-2.0. `Kconfig` and `Makefile` are ours (kernel/patches/0027 adds the directory to
drivers/media/platform). Needs kernel/patches/0026 (xlnx_vcu: struct xvcu_device, xvcu_get_*, child devices).

Only the decoder: the encoder is the mainline allegro-dvt driver (V4L2), AMD's al5e is not built.
Userspace: Xilinx/vcu-ctrl-sw (lib_decode) on /dev/allegroDecodeIP. Firmware al5d.fw / al5d_b.fw
(vendor/amd/common/firmware/vcu, from Xilinx/vcu-firmware xlnx_rel_v2025.2).
