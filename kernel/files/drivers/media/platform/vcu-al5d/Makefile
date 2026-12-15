# SPDX-License-Identifier: GPL-2.0
# AMD VCU decoder: Xilinx/vcu-modules microblaze/{common,al5d} (common renamed allegro -> al5-common: the mainline
# allegro-dvt encoder is module "allegro")
ccflags-y += -I$(src)/include
# AMD's sources as they are, under the ACK's -Werror W=1 set: functions shared between files without a prototype
# in a header, one unused helper, and al5d_ioctl's ~6 KB of on-stack argument structs (arm64 stack 16 KB)
ccflags-y += -Wno-missing-prototypes -Wno-unused-function -Wframe-larger-than=8192
obj-$(CONFIG_VIDEO_VCU_AL5D) += al5-common.o al5d.o
al5-common-y := common/al_alloc.o common/al_alloc_ioctl.o common/al_buffers_pool.o common/al_char.o \
		common/al_codec.o common/al_dmabuf.o common/al_user.o common/al_vcu.o common/al_mail.o \
		common/al_codec_mails.o common/al_mailbox.o common/al_list.o common/al_queue.o \
		common/mcu_interface.o common/mcu_utils.o common/al_group.o common/xil_l2_prefetch.o common/xil_clk.o
al5d-y := al5d/al_dec.o al5d/dec_mails_factory.o al5d/dec_user.o
