# drm_hwcomposer composer3 on the ZynqMP DPSUB (gfx plane), as a plain vendor service (/vendor/bin/hw, its own
# hwc3-drm.rc and VINTF fragment), not the com.android.hardware.graphics.composer.drm_hwcomposer APEX that dragonboard
# uses: on AOSP 17 the APEX's libui loads the stable-C mapper with android_load_sphal_library(), finds no sphal/vendor
# namespace from the APEX linker section ("Loading mapper.minigbm_gd.so from current namespace instead of sphal
# namespace"), fails, and hwcomposer aborts with "gralloc-mapper is missing". In the [vendor] section the current
# namespace has /vendor/lib64, so the mapper loads. Label: device/amd/common/sepolicy/file_contexts.
PRODUCT_PACKAGES += \
    android.hardware.composer.hwc3-service.drm
