# SPDX-License-Identifier: GPL-2.0
# Xilinx DRM KMS framework for PL display pipelines (see Kconfig); objects as linux-xlnx drivers/gpu/drm/xlnx/Makefile
xlnx_drm-objs += xlnx_crtc.o xlnx_drv.o xlnx_fb.o xlnx_gem.o
xlnx_drm-$(CONFIG_DRM_XLNX_BRIDGE) += xlnx_bridge.o
obj-$(CONFIG_DRM_XLNX) += xlnx_drm.o
obj-$(CONFIG_DRM_XLNX_BRIDGE_VTC) += xlnx_vtc.o
obj-$(CONFIG_DRM_XLNX_MIXER) += xlnx_mixer.o

obj-y += hdmi20/
