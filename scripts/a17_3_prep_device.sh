#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Prepare the AOSP 17 tree for the AMD ZynqMP targets (after repo sync; this repo is the tree's device/amd):
#   device/amd/vendor/amd -> vendor/amd   our board files (kernel/dtb hookup, VCU firmware, .find-ignore markers) next
#                                         to the manifest's projects there (kernel, bootloader, external/)
# and the GloDroid graphics stack (Mesa lima via aospext, minigbm with the gbm_mesa backend):
#   - GloDroid PinePhone patches (Android 15, Mali-400 MP2) on vendor/amd/external/minigbm (git am)
#     and external/mesa3d (git apply), from vendor/amd/external/glodroid-pinephone (synced, pinned)
#   - device/amd/patches/<project path>/*.patch of our own (git apply)
# Safe to run again: the patched projects are reset to their manifest revision and patched again each time.
# Usage: device/amd/scripts/a17_3_prep_device.sh [AOSP tree, default the tree this script is in]

SRC=$(cd $(dirname $0); pwd)
TOP=$(cd $SRC/..; pwd)
AOSP=${1:-${AOSP:-$(cd $TOP/../..; pwd)}}
[ -f $AOSP/build/envsetup.sh ] || { echo "not an AOSP tree: $AOSP (repo init + repo sync first)"; exit 1; }
GD_PP=$AOSP/vendor/amd/external/glodroid-pinephone
for d in $GD_PP vendor/amd/external/aospext vendor/amd/external/minigbm vendor/amd/kernel_common \
         vendor/amd/kernel_prebuilts/rust-toolchain vendor/amd/kernel_prebuilts/clang-tools vendor/amd/kernel_prebuilts/build-tools \
         vendor/amd/bootloader/u-boot-xlnx vendor/amd/bootloader/arm-trusted-firmware vendor/amd/bootloader/embeddedsw; do
    case $d in /*) ;; *) d=$AOSP/$d ;; esac
    [ -d $d ] || { echo "missing $d: repo sync first (zynqmp-android17-qpr2 manifest)"; exit 1; }
done
GIT_ID="-c user.name=a17_prep_device -c user.email=a17_prep_device@localhost"

# Host tools aospext needs for Mesa 25.3: meson >= 1.4 (Ubuntu 24.04 has 1.3.2), ninja (meson's backend; AOSP's
# prebuilt ninja is not in PATH), python3 mako: the venv from a17_1_host_setup.sh (a17_6_build.sh puts it in PATH).
export PATH=$AOSP/.venv/bin:$PATH
python3 -c "import mako" 2>/dev/null || { echo "missing python3 mako: a17_1_host_setup.sh"; exit 1; }
MV=$(meson --version 2>/dev/null)
if [ -z "$MV" ] || [ "$(printf '%s\n' 1.4.0 "$MV" | sort -V | head -1)" != "1.4.0" ]; then
    echo "need meson >= 1.4 (have '${MV:-none}'): a17_1_host_setup.sh"
    exit 1
fi
command -v ninja > /dev/null || { echo "need ninja: a17_1_host_setup.sh"; exit 1; }

# vendor/amd also holds synced projects and generated files (kernel Image, BOOT.BIN): only copy ours over it
mkdir -p $AOSP/vendor/amd
cp -rf $TOP/vendor/amd/. $AOSP/vendor/amd/

# Own key for updates over the network (2026-12-28): OTA_KEY = path without .pk8 / .x509.pem, outside this repository.
# Only the certificate goes into the tree and the image; without a key the updates are signed with AOSP's test key.
OTA_KEY=${OTA_KEY:-$HOME/.android-certs/ota}
if [ -f $OTA_KEY.x509.pem ]; then
    mkdir -p $AOSP/device/amd/common/security
    cp -f $OTA_KEY.x509.pem $AOSP/device/amd/common/security/ota.x509.pem || exit 1
    echo "updates: this image accepts only packages signed with $OTA_KEY"
else
    rm -f $AOSP/device/amd/common/security/ota.x509.pem      # of an earlier run with a key
    echo "updates: no key $OTA_KEY, AOSP's public test key is used"
fi
# OTA_SERVER = the address the OTAUpdate app starts with (2026-12-28). For the prebuilt images of the public releases it is the
# ota/ folder of the repository on GitHub; these need the own key. Without it: the overlay in this repository, if any.
OV=$AOSP/device/amd/common/overlay_ota/device/amd/common/shared/apps/updater/res/values/config.xml
if [ -n "$OTA_SERVER" ]; then
    case $OTA_SERVER in
        *[!A-Za-z0-9:/._-]*) echo "OTA_SERVER: bad address $OTA_SERVER"; exit 1 ;;
        https://raw.githubusercontent.com/*)
            [ -f $OTA_KEY.x509.pem ] || { echo "OTA_SERVER on GitHub needs an own key ($OTA_KEY)"; exit 1; } ;;
    esac
    mkdir -p $(dirname $OV)
    printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<!-- made by a17_3_prep_device.sh -->' '<resources>' \
        "    <string name=\"config_ota_server\" translatable=\"false\">$OTA_SERVER</string>" '</resources>' > $OV || exit 1
    echo "updates: the OTAUpdate app looks at $OTA_SERVER"
elif grep -qs "made by a17_3_prep_device.sh" $OV; then
    rm -f $OV      # of an earlier run with OTA_SERVER
fi

# Video demo (Next Player + two clips, device/amd/common/shared/media/demo_video/README.md): the APK is in prebuilt/;
# if it is missing or differs from prebuilt/fetch.list, it is downloaded once (cache) and checked against the list.
# DEMO_VIDEO=0: no demo, its directory leaves the tree (Soong would stop at the missing APK).
DV=$AOSP/device/amd/common/shared/media/demo_video
if [ "${DEMO_VIDEO:-1}" = 0 ]; then
    rm -rf $DV
    echo "video demo: off (DEMO_VIDEO=0)"
elif [ -d $DV ]; then
    DVC=${XDG_CACHE_HOME:-$HOME/.cache}/zynqmp_demo_video
    mkdir -p $DVC
    while read -r sum name url; do
        case "$sum" in ''|\#*) continue ;; esac
        if echo "$sum  $DV/prebuilt/$name" | sha256sum --quiet -c - > /dev/null 2>&1; then
            continue    # in the repo, as listed
        fi
        if ! echo "$sum  $DVC/$name" | sha256sum --quiet -c - > /dev/null 2>&1; then
            echo "video demo: $url"
            curl -fsSL --retry 3 -o "$DVC/$name.part" "$url" || { echo "download failed (DEMO_VIDEO=0 builds without the demo)"; exit 1; }
            echo "$sum  $DVC/$name.part" | sha256sum --quiet -c - || { rm -f "$DVC/$name.part"; echo "sha256 of $name differs from fetch.list"; exit 1; }
            mv -f "$DVC/$name.part" "$DVC/$name"
        fi
        cp -f "$DVC/$name" $DV/prebuilt/
    done < $DV/prebuilt/fetch.list
    echo "video demo: player OK in $DV/prebuilt"
fi

# Google Chrome (device/amd/common/shared/apps/google_chrome/README.md): Google's APK is not in any repository (no
# redistribution). CHROME_APK=<arm64 standalone APK> puts it into the module; without one there (prebuilt/
# GoogleChrome.apk) the image is built without Chrome.
GC=$AOSP/device/amd/common/shared/apps/google_chrome/prebuilt
if [ -n "$CHROME_APK" ]; then
    [ -f "$CHROME_APK" ] || { echo "CHROME_APK: no file $CHROME_APK"; exit 1; }
    mkdir -p $GC && cp -f "$CHROME_APK" $GC/GoogleChrome.apk
fi
if [ -f $GC/GoogleChrome.apk ]; then
    echo "Google Chrome: $(sha256sum < $GC/GoogleChrome.apk | cut -c1-16)... in $GC"
else
    echo "Google Chrome: no APK (CHROME_APK=<path>), the image is built without it"
fi

# Patched projects start clean on every run: back to the revision repo synced them to ($REPO_LREV, the manifest
# revision), local commits and changes and untracked files dropped, then every patch applied again. So a changed or
# new patch is picked up, and a rerun never meets half-applied state.
MG=vendor/amd/external/minigbm
OURS=$(cd $TOP/patches 2>/dev/null && find . -name "*.patch" -printf "%h\n" | sort -u | sed "s|^\./||")
REPO=$(command -v repo || echo $HOME/bin/repo)
# Each project once: our patches/ may name minigbm or mesa3d too, and repo forall runs projects in parallel, so a
# project listed twice would race two resets on one repo
RESET=$(printf '%s\n' $MG external/mesa3d $OURS | sort -u)
echo "reset to the manifest revision:" $RESET
(cd $AOSP && $REPO forall $RESET -c 'git reset -q --hard $REPO_LREV && git clean -qfd') || { echo "reset failed"; exit 1; }

# minigbm: GloDroid series via git am (adds meson.build, gbm_mesa + dmabuf_heap backends,
# vendor.gralloc.minigbm.backend property)
echo "minigbm: GloDroid series ($(ls $GD_PP/patches-aosp/glodroid/vendor/minigbm/*.patch | wc -l) patches)"
git -C $AOSP/$MG $GIT_ID am -q $GD_PP/patches-aosp/glodroid/vendor/minigbm/*.patch || { git -C $AOSP/$MG am --abort; exit 1; }

# Mesa (AOSP 17 external/mesa3d, 25.3): GloDroid lima/EGL patches + our own patches/<project>/
apply_patch() {   # <project dir> <patch>
    echo "${1#$AOSP/}: $(basename $2)"
    git -C $1 apply $2 || { echo "patch failed: $2"; exit 1; }
}
# Not GloDroid 0002 "lima: Disable tiling for all buffers (even non-shared)": it makes every lima texture and render
# target linear (its own TODO: keep non-shared buffers tiled); Mali-400 samples tiled textures much faster. Upstream
# lima again: non-shared resources tiled, shared/scanout linear. A/B at runtime without a build:
# setprop debug.mesa.lima.debug notiling (apps started afterwards get linear buffers again).
for p in $GD_PP/patches-aosp/glodroid/vendor/mesa3d/*.patch; do
    case $(basename $p) in 0002-lima-Disable-tiling-for-all-buffers*) echo "skipped: $(basename $p)"; continue ;; esac
    # Not GloDroid 0001 "egl: android: Dequeue buffer for the next frame" either (Off 2026-12-26): it saves 0.14 ms, but with
    # BLASTBufferQueue the buffer is often not free yet at that point. The render thread waited for it (up to 11 ms), and
    # Choreographer took that for a full queue and skipped a frame in each movement (app drawer, shade).
    case $(basename $p) in 0001-egl-android-Dequeue-buffer-for-the-next-frame*) echo "skipped: $(basename $p)"; continue ;; esac
    apply_patch $AOSP/external/mesa3d $p
done
for proj in $OURS; do
    for p in $TOP/patches/$proj/*.patch; do apply_patch $AOSP/$proj $p; done
done

echo "vendor/amd and the patched projects ready in $AOSP; next: a17_4_kernel.sh"
