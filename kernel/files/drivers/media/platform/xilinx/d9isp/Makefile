# SPDX-License-Identifier: GPL-2.0
#
# d9ISP unified V4L2 driver (Copyright (C) 2026 Dmitriy Ivashin)
#
# In the kernel tree: CONFIG_VIDEO_D9ISP. Out of tree, against a configured kernel:
#   make -C <kernel> M=$PWD CONFIG_VIDEO_D9ISP=m \
#        KCFLAGS=-I<this tree's files>/include ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- modules

obj-$(CONFIG_VIDEO_D9ISP) += d9isp.o
d9isp-y := d9isp-core.o d9isp-csi2rx.o d9isp-3a.o d9isp-af.o d9isp-blocks.o d9isp-ctrls.o d9isp-video.o
