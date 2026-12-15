# ZynqMP VCU encoder firmware (Allegro DVT, v2019.2)

`al5e.fw` (MCU codec firmware) and `al5e_b.fw` (MCU boot firmware) of the ZynqMP EV Video Codec Unit (XCZU7EV on
the ZCU104, the K26 SOM on the KV260), from the AMD/Xilinx Android 8.1 release for ZCU104/ZCU106 (2019.2,
`hardware/xilinx/vcu/vcu-firmware/1.0.0`, copied 2026-12-10). Licence: `LICENSE` (Allegro DVT2, MIT-style).

These are exactly the files the mainline/ACK V4L2 encoder driver accepts: `drivers/media/platform/allegro-dvt`
recognizes firmware by file size, and its "v2019.2" entry expects `al5e_b.fw` = 14680 bytes and `al5e.fw` =
126572 bytes. The decoder firmware (`al5d*.fw`) of the same release is not here: the ACK has no VCU decoder driver.

Decoder (2026-12-14): `al5d.fw` (44556 bytes) and `al5d_b.fw` (14656 bytes) from https://github.com/Xilinx/vcu-firmware
`xlnx_rel_v2025.2` (`1.0.0/lib/firmware`, licence `LICENSE-al5d.md`: Allegro DVT binary licence, redistributable).
They go with AMD's al5d driver (Xilinx/vcu-modules master, kernel/files/drivers/media/platform/vcu-al5d) and
vcu-ctrl-sw 2025.2 (same mailbox protocol), not with the 2019.2 encoder files above: encoder and decoder have
separate MCUs, each loads its own firmware.

Not installed in any image yet. Using the VCU (H.264/HEVC encode) needs:
- a PL design that enables the VCU block (VCU IP in the XSA/bitstream; the generic `zcu104`/`kv260` products have
  no bitstream) and its device-tree nodes (`xlnx,vcu` clock/reset glue, `allegro,al5e-1.1` encoder);
- kernel: `CONFIG_COMMON_CLK_XLNX_VCU` (drivers/clk/xilinx/xlnx_vcu.c) and `CONFIG_VIDEO_ALLEGRO_DVT`;
- the firmware in `/vendor/firmware` (`firmware_class.path=/vendor/firmware/` is on the kernel command line):
  `PRODUCT_COPY_FILES += vendor/amd/common/firmware/vcu/al5e.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/al5e.fw` (same
  for `al5e_b.fw`);
- a Codec2 V4L2 encoder component (e.g. AOSP `external/v4l2_codec2`) in place of the Android 8 OMX IL
  (`libOMX.allegro.*`, OMX is gone from current Android).
