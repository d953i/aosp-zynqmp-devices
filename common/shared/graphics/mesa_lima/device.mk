#
# GLES 2.0 from Mesa lima (Mali-400 MP2), GloDroid common/graphics. Mali-400 is GLES 2.0 only (no AEP/3.x).
#
PRODUCT_PACKAGES += \
    libEGL_mesa \
    libGLESv1_CM_mesa \
    libGLESv2_mesa \
    libgallium_dri

PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.egl=mesa \
    ro.opengles.version=131072 \
    debug.hwui.renderer=skiagl

# No background/window blur (as low-end devices): SurfaceFlinger's multi-pass Kawase blur behind the notification
# shade took about half of its GPU time and SystemUI frames went 550 -> 300 ms median with blur off (measured
# 2026-12-12 at 1080p, settings global disable_window_blurs 1). SystemUI then uses its opaque scrims.
PRODUCT_VENDOR_PROPERTIES += \
    ro.surface_flinger.supports_background_blur=0
# AOSP 17 ignores that property: CrossWindowBlurListeners.CROSS_WINDOW_BLUR_SUPPORTED is hard-coded true, so
# WindowManager reported blur enabled and SystemUI set a 17 px background blur on the shade; SurfaceFlinger then
# composed the shade and every layer below it on the GPU (forceClientComposition) with a Kawase blur each frame.
# SystemUI's own switch (BlurUtils.supportsBlursOnWindowsBase) turns it off: ZCU104 720p shade swipes 2026-12-21,
# missed presents 208-293 -> 8-15 per 15 s, SystemUI 15-20 -> 20-27 fps, jank 74-86 % -> 30-34 %.
PRODUCT_PRODUCT_PROPERTIES += \
    persist.sysui.disableBlur=true

# Region sampling (luma of the screen behind the taskbar/navigation handle, for light/dark icons) at most once a
# second instead of every 100 ms: each sample is a GPU capture plus a CPU read of write-combined memory, ~35 ms,
# 3.3 per second while the launcher animated (2026-12-12). Icons follow a background change within 1 s.
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.region_sampling_period_ns=1000000000

# No GPU backpressure in SurfaceFlinger (as NXP i.MX8MP, init.imx8mp.rc): SF waited ~7 ms for its previous GPU
# composition before starting the next one, so one composition took just over a vsync and SF ran on every 2nd one.
# Off (2026-12-13, 720p notification shade swipes): SF compositions 25 -> 33 per second, SystemUI RenderThread wait
# for a free buffer 8.2 -> 5.5 ms, frame median 38 -> 28-34 ms. ro.surface_flinger.max_frame_buffer_acquired_buffers=3
# (NXP's other setting) measured no further gain.
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.enable_gl_backpressure=0

# Video (BT.709/BT.601 with the SMPTE 170M transfer, what decoders report) composed as sRGB (SurfaceFlinger's
# switch for this case): the two curves are nearly the same, and the 170M -> sRGB conversion in SurfaceFlinger's shader made the Mali-400
# take 38 ms per composition with a video layer (5 ms with it off; RGBA layers alone 5 ms). The PL compositor has
# no NV12 planes, so every video frame is composed on the GPU: H.264 1080p60 in Next Player 40 -> 54 fps
# (2026-12-15, SurfaceFlinger presents over 7 s, mostly start-up gaps left).
PRODUCT_VENDOR_PROPERTIES += \
    debug.sf.treat_170m_as_sRGB=1

# Overscroll at the end of a list as a uniform scale instead of the stretch shader (patches/frameworks/base/0005): the
# shader draws the list through an offscreen layer, ~33 ms per frame at 1024x768 on the Mali-400 (30 fps, 2026-12-23).
PRODUCT_VENDOR_PROPERTIES += \
    debug.hwui.uniform_stretch=true

# OpenGL ES 3.x in software for chosen apps only: ANGLE (/system libEGL_angle, always built) on SwiftShader Vulkan.
# Per app: settings put global angle_gl_driver_selection_pkgs <pkg>; ... angle_gl_driver_selection_values angle.
# For apps that need ES 3 (Chromium 149 WebView without its GLES2 fallback: init.common.rc). No
# android.hardware.vulkan.* feature files: apps that check for Vulkan still see none, and SurfaceFlinger stays on
# GL (debug.renderengine.backend) so the GPU keeps composing.
PRODUCT_REQUIRES_INSECURE_EXECMEM_FOR_SWIFTSHADER := true
PRODUCT_PACKAGES += \
    vulkan.pastel
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.vulkan=pastel \
    debug.renderengine.backend=skiaglthreaded
