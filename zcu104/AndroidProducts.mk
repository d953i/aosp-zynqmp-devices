#
# AMD ZCU104 (XCZU7EV), device zcu104, product zcu104. The PL design is a build option, not a product
# (scripts/zcu104_pl.conf): none (BOOT.BIN without a bitstream) or zcu104_vcu (VCU, RGBA->NV12 converter and the
# PL display compositor); only the kernel's dtb and BOOT.BIN differ.
#

PRODUCT_MAKEFILES := \
    $(LOCAL_DIR)/zcu104.mk

COMMON_LUNCH_CHOICES := \
    zcu104-cp4a-userdebug \
    zcu104-trunk_staging-userdebug
