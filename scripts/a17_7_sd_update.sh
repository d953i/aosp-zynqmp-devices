#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Step 7, second variant: instead of the whole SD-card package, update a card that already has the A16 layout
# (written once with a17_7_sd_images.sh's package / a17_sd_write.sh) in this machine's card reader, only the
# partitions asked for, both slots (~2 GB instead of 12 GB, about two minutes):
#   1. out_amd_<target>/deploy/ as a17_7_sd_images.sh makes it (SD_IMAGE=0: no SD package, the old one stays)
#   2. sudo deploy/a17_sd_update.sh with the remaining arguments
# Usage: a17_7_sd_update.sh [target, default zcu104] [-w] [-y] [-n] [/dev/sdX] [boot vendor_boot super bootbin | all]
#   parts default: boot vendor_boot super; misc is always zeroed (slot a, no pending recovery request)
#   -w  also erase user data (metadata + userdata; Android formats both on the next boot)
#   -y  no questions   -n  skip the read-back check
#   no /dev/sdX: lists the SD/USB disks and asks
# (env: AOSP, default the tree this script is in). Output on the terminal, a17_sd_images.log (deploy) and
# out_amd_<target>/a17_sd_update.log (card). For the package to share: a17_7_sd_images.sh <target>.

set -e
SRC=$(cd $(dirname $0); pwd)
PRODUCT=zcu104
case "$1" in zcu104*|kv260*) PRODUCT=$1; shift ;; esac
AOSP=${AOSP:-$(cd $SRC/../../..; pwd)}
export AOSP
T=$AOSP/out_amd_$PRODUCT

SD_IMAGE=0 bash $SRC/a17_7_sd_images.sh $PRODUCT && grep -q "^SD_IMAGES_RC=0" $T/a17_sd_images.log ||
    { echo "a17_7_sd_images.sh $PRODUCT failed: $T/a17_sd_images.log"; echo SD_UPDATE_RC=1; exit 1; }
echo "== deploy ready: $T/deploy ($(grep ^FINGERPRINT= $T/deploy/BUILD_INFO | cut -d= -f2-))"

echo "== card update, start $(date)" | tee $T/a17_sd_update.log
set +e
sudo $T/deploy/a17_sd_update.sh "$@" 2>&1 | tee -a $T/a17_sd_update.log
RC=${PIPESTATUS[0]}
echo "== done $(date)" | tee -a $T/a17_sd_update.log
echo SD_UPDATE_RC=$RC | tee -a $T/a17_sd_update.log
exit $RC
