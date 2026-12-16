# build 3 modules: vphy hdmi-rx and hdmi-tx
obj-$(CONFIG_XLNX_HDMI20_PHY) += xilinx-vphy.o
obj-$(CONFIG_XLNX_HDMI20_RX) += xilinx-hdmi-rx.o
obj-$(CONFIG_XLNX_HDMI20_TX) += xilinx-hdmi-tx.o
obj-$(CONFIG_XLNX_DP159) += dp159.o

# in same cases only used to check against presence, i.e. >0, actual number is not used
ccflags-y := -DXPAR_XVPHY_NUM_INSTANCES=4
ccflags-y += -DXPAR_XHDMIPHY1_NUM_INSTANCES=4
ccflags-y += -DXPAR_XV_HDMIRXSS_NUM_INSTANCES=4
ccflags-y += -DXPAR_XV_HDMITXSS_NUM_INSTANCES=4
ccflags-y += -DXPAR_XV_HDMIRX_NUM_INSTANCES=4
ccflags-y += -DXPAR_XV_HDMITX_NUM_INSTANCES=4
ccflags-y += -DXPAR_XVTC_NUM_INSTANCES=4

ccflags-y += -DXPAR_VPHY_0_TRANSCEIVER=5
ccflags-y += -DXPAR_VPHY_0_RX_PROTOCOL=1
ccflags-y += -DXPAR_VPHY_0_TX_PROTOCOL=1
ccflags-y += -DXPAR_HDMIPHY1_0_TRANSCEIVER=7
# Below two parameters are notused anywhere in the code
ccflags-y += -DXPAR_HDMIPHY1_0_RX_PROTOCOL=1
ccflags-y += -DXPAR_HDMIPHY1_0_TX_PROTOCOL=1
ccflags-y += -DXPAR_XV_HDMIRX_0_DEVICE_ID=0
ccflags-y += -DXPAR_XV_HDMITX_0_DEVICE_ID=0

ccflags-y += -DXPAR_XHDCP_NUM_INSTANCES=4
ccflags-y += -DXPAR_XHDCP22_RX_NUM_INSTANCES=4
ccflags-y += -DXPAR_XHDCP22_TX_NUM_INSTANCES=4
ccflags-y += -DXPAR_XHDCP22_MMULT_NUM_INSTANCES=4
ccflags-y += -DXPAR_XHDCP22_CIPHER_NUM_INSTANCES=8
ccflags-y += -DXPAR_XHDCP22_RNG_NUM_INSTANCES=8
ccflags-y += -DXPAR_XTMRCTR_NUM_INSTANCES=16

ccflags-y += -I${src}/phy-xilinx-vphy

# the BSP code uses C99 style declarations. The kernel is on C89, but steps to C11 are underway.
ccflags-y += -Wno-declaration-after-statement
ccflags-y += -Wno-unused-function
ccflags-y += -Wno-unused-label
ccflags-y += -Wno-unused-value
ccflags-y += -Wno-unused-variable

# V4L2 (HDMI RX)
xilinx-hdmi-rx-objs := xilinx-hdmirx.o

# the C API around the IP registers
CFLAGS_xilinx-hdmirx.o += -I$(src)/xilinx-hdmi-rx/
CFLAGS_xilinx-hdmirx.o += -I$(src)/include/
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirx.o
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirx_sinit.o
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirx_intr.o
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirxss.o
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirxss_log.o
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirxss_coreinit.o
xilinx-hdmi-rx-objs += xilinx-hdmi-rx/xv_hdmirxss_hdcp.o
xilinx-hdmi-rx-objs += xlnx_hdmirx_audio.o

# DRM (HDMI TX)
xilinx-hdmi-tx-objs := xilinx_drm_hdmi.o

# the C API around the IP registers
CFLAGS_xilinx_drm_hdmi.o += -I$(src)/xilinx-hdmi-tx/
CFLAGS_xilinx_drm_hdmi.o += -I$(src)/include/ -I$(src)/..

xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitx.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitx_sinit.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitx_intr.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitxss.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitxss_log.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitxss_coreinit.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xv_hdmitxss_hdcp.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xvtc.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xvtc_intr.o
xilinx-hdmi-tx-objs += xilinx-hdmi-tx/xvtc_sinit.o
xilinx-hdmi-tx-objs += xlnx_hdmitx_audio.o

# PHY (HDMI RX/TX)
xilinx-vphy-objs := phy-vphy.o

# the C API around the IP registers
CFLAGS_phy-vphy.o += -I$(src)/phy-xilinx-vphy/
CFLAGS_phy-vphy.o += -I$(src)/include/
xilinx-vphy-objs += phy-xilinx-vphy/xdebug.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_i.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_gthe4.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_mmcme4.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_hdmi.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_hdmi_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_log.o
xilinx-vphy-objs += phy-xilinx-vphy/xvphy_sinit.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_i.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_gtye5.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_mmcme5.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_hdmi.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_hdmi_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_log.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdmiphy1_sinit.o
xilinx-vphy-objs += phy-xilinx-vphy/xvidc.o
xilinx-vphy-objs += phy-xilinx-vphy/xvidc_timings_table.o

#hdmi common
xilinx-vphy-objs += phy-xilinx-vphy/xv_hdmic.o
xilinx-vphy-objs += phy-xilinx-vphy/xv_hdmic_vsif.o

#hdcp1x sources
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_platform.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_port.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_port_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_port_hdmi_rx.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_port_hdmi_tx.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_cipher.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_cipher_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_rx.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_tx.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_intr.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_sinit.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp1x_selftest.o

#hdcp22 common
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_cipher.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_cipher_sinit.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_mmult.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_mmult_sinit.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_rng.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_rng_sinit.o

#hdcp library
xilinx-vphy-objs += phy-xilinx-vphy/bigdigits.o
xilinx-vphy-objs += phy-xilinx-vphy/aes.o
xilinx-vphy-objs += phy-xilinx-vphy/hmac.o
xilinx-vphy-objs += phy-xilinx-vphy/sha1.o
xilinx-vphy-objs += phy-xilinx-vphy/sha2.o

#hdcp key/password decryption
xilinx-vphy-objs += phy-xilinx-vphy/aes256.o

#timer
xilinx-vphy-objs += phy-xilinx-vphy/xtmrctr.o
xilinx-vphy-objs += phy-xilinx-vphy/xtmrctr_l.o
xilinx-vphy-objs += phy-xilinx-vphy/xtmrctr_sinit.o
xilinx-vphy-objs += phy-xilinx-vphy/xtmrctr_options.o
xilinx-vphy-objs += phy-xilinx-vphy/xtmrctr_intr.o

#hdcp22-tx
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_tx.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_tx_crypt.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_tx_sinit.o

#hdcp22-rx
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_rx.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_rx_crypt.o
xilinx-vphy-objs += phy-xilinx-vphy/xhdcp22_rx_sinit.o

# ACK (added by kernel/xlnx_import.sh): vendor code written for standalone use, its warnings must not fail the
# CONFIG_WERROR build. AMD's bare-metal layer (phy-xilinx-vphy/, xilinx-hdmi-tx/, xilinx-hdmi-rx/) is built without
# kCFI: it calls its interrupt handlers through casted function pointers (void (*)(XVphy *) as void (*)(void *)),
# which kCFI traps. Only that layer calls them; the Linux glue (phy-vphy.c, xilinx_drm_hdmi.c, xilinx-hdmirx.c)
# keeps kCFI, and its callbacks called from the layer are not checked there.
ccflags-y += -Wno-error
xlnx-bsp-objs := $(filter phy-xilinx-vphy/% xilinx-hdmi-tx/% xilinx-hdmi-rx/%,$(xilinx-vphy-objs) $(xilinx-hdmi-tx-objs) $(xilinx-hdmi-rx-objs))
$(foreach o,$(xlnx-bsp-objs),$(eval CFLAGS_REMOVE_$(o) += $(CC_FLAGS_CFI)))
