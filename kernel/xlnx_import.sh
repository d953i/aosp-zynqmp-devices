#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Import the AMD/Xilinx PL video drivers that the ACK (android17-6.18) lacks into kernel/files/, for the ZCU104 VCU
# HDMI ROI TRD design (ZCU104_PL=zcu104_trd): HDMI 1.4/2.0 TX/RX subsystems + Video PHY Controller + DP159 retimer
# (Xilinx hdmi-modules), the Xilinx DRM framework + video mixer, frame buffer read/write DMA, the V4L2 video
# pipeline (VPSS scaler/CSC, VTC, TPG) and the IDT 8T49N241 HDMI clock (linux-xlnx).
# The files are copied as they are; our changes for the ACK are kernel/patches/*xlnx* (applied by a17_4 after the
# files). Run again to update to newer AMD releases (then re-check the patches).
#
# Usage: xlnx_import.sh <linux-xlnx checkout> <hdmi-modules checkout>
#   linux-xlnx:   https://github.com/Xilinx/linux-xlnx    branch xlnx_rebase_v6.18_LTS_2026.1_update (same kernel as the ACK)
#   hdmi-modules: https://github.com/Xilinx/hdmi-modules  branch xlnx_rel_v2025.2 (HDMI 1.4/2.0 + VPHY; linux-xlnx
#                 in-tree has only the HDMI 2.1 subsystems)
# Both GPL-2.0 (kernel); hdmi-modules embeds AMD's MIT/BSD-style bare-metal driver sources (LICENSE.md there).
# Claude 2026-12-11

set -e
LX=$(cd "${1:?linux-xlnx checkout}"; pwd)
HM=$(cd "${2:?hdmi-modules checkout}"; pwd)
F=$(cd $(dirname $0); pwd)/files
[ -f $LX/drivers/gpu/drm/xlnx/xlnx_drv.c ] || { echo "not a linux-xlnx tree: $LX"; exit 1; }
[ -f $HM/hdmi/xilinx_drm_hdmi.c ] || { echo "not an hdmi-modules tree: $HM"; exit 1; }

X=$(cd $(dirname $0); pwd)/xlnx
put() {  # <src file> <dst path under files/>
    mkdir -p $(dirname $F/$2); cp -f $1 $F/$2
}

# Xilinx DRM framework + video mixer: own directory drivers/gpu/drm/xlnx_pl (the ACK's drivers/gpu/drm/xlnx is the
# mainline zynqmp-dpsub, left alone); Kconfig/Makefile there come from kernel/patches
D=drivers/gpu/drm/xlnx_pl
for f in xlnx_drv.c xlnx_drv.h xlnx_crtc.c xlnx_crtc.h xlnx_fb.c xlnx_fb.h xlnx_gem.c xlnx_gem.h \
         xlnx_bridge.c xlnx_bridge.h xlnx_mixer.c xlnx_vtc.c; do
    put $LX/drivers/gpu/drm/xlnx/$f $D/$f
done

# HDMI 1.4/2.0 TX/RX subsystems, Video PHY Controller (hdmi-modules/hdmi) and the DP159 retimer (misc)
rm -rf $F/$D/hdmi20
mkdir -p $F/$D/hdmi20
cp -a $HM/hdmi/. $F/$D/hdmi20/
put $HM/misc/dp159.c $D/hdmi20/dp159.c
# our Kconfig/Makefile for xlnx_pl (kernel/xlnx/); hdmi-modules' out-of-tree obj-m list becomes Kconfig symbols, and
# the bridge header is next door (hdmi20 sits in xlnx_pl, not in out-of-tree ../drivers/gpu/drm/xlnx)
put $X/xlnx_pl.Kconfig $D/Kconfig
put $X/xlnx_pl.Makefile $D/Makefile
sed -i -e 's|^obj-m += xilinx-vphy.o xilinx-hdmi-rx.o xilinx-hdmi-tx.o|obj-$(CONFIG_XLNX_HDMI20_PHY) += xilinx-vphy.o\nobj-$(CONFIG_XLNX_HDMI20_RX) += xilinx-hdmi-rx.o\nobj-$(CONFIG_XLNX_HDMI20_TX) += xilinx-hdmi-tx.o\nobj-$(CONFIG_XLNX_DP159) += dp159.o|' \
       -e 's| -Idrivers/gpu/drm/xilinx/| -I$(src)/..|' $F/$D/hdmi20/Makefile
grep -q 'CONFIG_XLNX_HDMI20_PHY' $F/$D/hdmi20/Makefile || { echo "hdmi20/Makefile: obj-m line not found"; exit 1; }
cat >> $F/$D/hdmi20/Makefile <<'EOF'

# ACK (added by kernel/xlnx_import.sh): vendor code written for standalone use, its warnings must not fail the
# CONFIG_WERROR build. AMD's bare-metal layer (phy-xilinx-vphy/, xilinx-hdmi-tx/, xilinx-hdmi-rx/) is built without
# kCFI: it calls its interrupt handlers through casted function pointers (void (*)(XVphy *) as void (*)(void *)),
# which kCFI traps. Only that layer calls them; the Linux glue (phy-vphy.c, xilinx_drm_hdmi.c, xilinx-hdmirx.c)
# keeps kCFI, and its callbacks called from the layer are not checked there.
ccflags-y += -Wno-error
xlnx-bsp-objs := $(filter phy-xilinx-vphy/% xilinx-hdmi-tx/% xilinx-hdmi-rx/%,$(xilinx-vphy-objs) $(xilinx-hdmi-tx-objs) $(xilinx-hdmi-rx-objs))
$(foreach o,$(xlnx-bsp-objs),$(eval CFLAGS_REMOVE_$(o) += $(CC_FLAGS_CFI)))
EOF
sed -i 's|#include "../drivers/gpu/drm/xlnx/xlnx_bridge.h"|#include "../xlnx_bridge.h"|' $F/$D/hdmi20/*.c

# frame buffer read/write DMA
put $LX/drivers/dma/xilinx/xilinx_frmbuf.c drivers/dma/xilinx/xilinx_frmbuf.c
put $LX/include/linux/dma/xilinx_frmbuf.h include/linux/dma/xilinx_frmbuf.h
put $LX/include/linux/dma/xilinx_video_dma_common.h include/linux/dma/xilinx_video_dma_common.h
# (AI layout formatter DMA: not in the TRD, the header's stubs are enough for xilinx-dma.c)
put $LX/include/linux/dma/xilinx_ai_layout_formatter.h include/linux/dma/xilinx_ai_layout_formatter.h

# V4L2 video pipeline: linux-xlnx's drivers/media/platform/xilinx as a whole (superset of mainline's: VPSS, multi-
# scaler, HDMI 2.1 RX, ...; only what the TRD needs gets enabled)
rm -rf $F/drivers/media/platform/xilinx
mkdir -p $F/drivers/media/platform/xilinx
cp -a $LX/drivers/media/platform/xilinx/. $F/drivers/media/platform/xilinx/
put $LX/include/media/hdr-ctrls.h include/media/hdr-ctrls.h
put $LX/include/uapi/linux/xilinx-v4l2-controls.h include/uapi/linux/xilinx-v4l2-controls.h
[ -f $LX/include/dt-bindings/media/xilinx-vip.h ] && put $LX/include/dt-bindings/media/xilinx-vip.h include/dt-bindings/media/xilinx-vip.h

# IDT 8T49N241 jitter attenuator (the ZCU104 HDMI reference clock)
rm -rf $F/drivers/clk/idt
mkdir -p $F/drivers/clk/idt
cp -a $LX/drivers/clk/idt/. $F/drivers/clk/idt/

# provenance (kernel/xlnx/, not in files/: that is copied into the kernel tree)
{
    echo "# imported by kernel/xlnx_import.sh $(date +%Y-%m-%d)"
    echo "linux-xlnx   $(git -C $LX rev-parse HEAD 2>/dev/null) $(git -C $LX rev-parse --abbrev-ref HEAD 2>/dev/null)"
    echo "hdmi-modules $(git -C $HM rev-parse HEAD 2>/dev/null) $(git -C $HM rev-parse --abbrev-ref HEAD 2>/dev/null)"
} > $X/imported.txt
cat $X/imported.txt
echo "imported into $F"
