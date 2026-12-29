#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Build an AMD AOSP 17 target (lunch product): a17_6_build.sh [target] [release] [variant] [extra m args...]
#   default zcu104 cp4a userdebug; JOBS (default the CPU count)
# Output on the terminal and in out_amd_<target>/a17_build.log (BUILD_RC=<rc> at the end; exit status 0 = success).
# The build runs under `script` (util-linux) so Soong sees a terminal and shows its compact status line (through a
# pipe it prints every action); the log then holds the terminal output incl. control characters (less -R). Soong's
# own full logs are in the out dir as usual: verbose.log.gz, error.log.
# AOSP tree $AOSP (default the tree this script is in). Run a17_3_prep_device.sh, a17_4_kernel.sh <target> and
# a17_5_bootfw.sh <target> first.
# aospext (Mesa, minigbm) needs meson >= 1.4 and python3 mako: venv $AOSP/.venv is put first in PATH.
#
# One out dir per target: OUT_DIR=out_amd_<target> in the tree, so every product keeps its own build (with one shared
# out/, products of one device share out/target/product/<device> and lunching another product wipes the images).
# Our steps put their output for the target in there too (kernel/, bootfw/, deploy/, a17_*.log). About 110 GB per
# out dir.
# No ccache (as NXP): AOSP 17 runs build commands with the source tree read-only, so
# AOSP 16's shared $AOSP/.ccache failed every compile ("ccache: error: Read-only file system") and
# BUILD_BROKEN_SRC_DIR_RW_ALLOWLIST := .ccache stopped the sandbox ("Couldn't mount '.ccache'").

PRODUCT=${1:-zcu104}; RELEASE=${2:-cp4a}; VARIANT=${3:-userdebug}
shift $(( $# < 3 ? $# : 3 ))   # the rest goes to m
AOSP=${AOSP:-$(cd $(dirname $0)/../../..; pwd)}
JOBS=${JOBS:-$(nproc)}
export OUT_DIR=out_amd_$PRODUCT
[ -f $AOSP/build/envsetup.sh ] || { echo "not an AOSP tree: $AOSP (repo sync first)"; exit 1; }
mkdir -p $AOSP/$OUT_DIR
L=$AOSP/$OUT_DIR/a17_build.log

# run the rest of this script under script(1): a terminal for Soong, everything also into the log
if [ "$A17_UNDER_SCRIPT" != 1 ]; then
    command -v script > /dev/null || { echo "no script (util-linux)"; exit 1; }
    A17_UNDER_SCRIPT=1 script -qefc "$(printf '%q ' bash "$0" "$PRODUCT" "$RELEASE" "$VARIANT" "$@")" $L
    exit $?
fi
[ -x $AOSP/.venv/bin/meson ] || { echo "no meson venv: run a17_1_host_setup.sh"; exit 1; }
export PATH=$AOSP/.venv/bin:$PATH

unset USE_CCACHE CCACHE_EXEC

# Version text for the user (Settings, SystemUI, OTAUpdate): AOSP shows only "17" for the quarterly releases too. What apps
# check stays 17 (ro.build.version.release); this is ro.build.version.release_or_preview_display.
case $RELEASE in cp4a) export PLATFORM_DISPLAY_VERSION="${PLATFORM_DISPLAY_VERSION:-17 QPR2}" ;; esac

cd $AOSP || exit 1
echo "== $PRODUCT-$RELEASE-$VARIANT -j$JOBS $* OUT_DIR=$OUT_DIR start $(date)"
source build/envsetup.sh
lunch $PRODUCT-$RELEASE-$VARIANT || { echo BUILD_RC=lunch; exit 1; }
START=$(date +%s)
m -j$JOBS "$@"
RC=$?
echo "== build rc=$RC in $(( ($(date +%s)-START)/60 )) min $(date)"
# lunch exports ANDROID_PRODUCT_OUT; no get_build_var here: after a long build it re-stats the whole (now uncached) tree for minutes
ls -la "$ANDROID_PRODUCT_OUT"/*.img 2>/dev/null
df -h $AOSP | tail -1
echo BUILD_RC=$RC
exit $RC
