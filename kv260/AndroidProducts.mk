#
# AMD Kria KV260 Vision AI Starter Kit: K26 SOM (XCK26, Mali-400 MP2, 4 GB PS DDR) on the KV260
# carrier. Display on the PS DisplayPort (monitor with EDID), Ethernet GEM3, USB host only.
#

PRODUCT_MAKEFILES := \
    $(LOCAL_DIR)/kv260.mk

COMMON_LUNCH_CHOICES := \
    kv260-cp4a-userdebug \
    kv260-trunk_staging-userdebug
