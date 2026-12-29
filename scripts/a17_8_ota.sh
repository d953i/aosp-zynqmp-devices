#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# OTA update for boards that already run this target: a17_8_ota.sh [target, default zcu104] [notes]
# Steps 3 and 4 as for an image, then this instead of step 6 (it runs step 6 with "otapackage"):
#   1. builds with a build number of its own (date and time, UTC): the OTAUpdate app compares the build times
#   2. makes the signed full A/B package (boot, vendor_boot, system, vendor, system_ext, product; not BOOT.BIN)
#   3. publishes it in $OTA_ROOT/<target>/<PL design>/ (ota/ota_publish.py), where ota/ota_server.py hands it out
# On the board: OTAUpdate app > Check for updates > Install > Restart now.
# The PL design is the one of the build (vendor/amd/<board>/kernel/pl.mk, step 4), named as the boot firmware does
# (ro.boot.amd_pl): a board with another bitstream does not see the package. BOOT.BIN is not part of an update: after
# changes to the boot firmware or the bitstream write it first (README, "Updates").
# Signed with the own key if there is one (OTA_KEY, default ~/.android-certs/ota, as in step 3), else with AOSP's test key.
# OTA_KEY=test: signs with the test key, for boards whose running image does not know the own key yet.
# For a public release on GitHub continue with ota/ota_github.py.
# Env: AOSP (default ~/aosp17_zynqmp), OTA_ROOT (default ~/ota_zynqmp), OTA_KEEP (packages kept, default 2), JOBS
# Needs about 6 GB free. Log: out_amd_<target>/a17_build.log (step 6), a17_ota.log; last line OTA_RC=<rc>.

SRC=$(cd $(dirname $0); pwd)
PRODUCT=${1:-zcu104}
NOTES=${2:-}
AOSP=${AOSP:-$HOME/aosp17_zynqmp}
OTA_ROOT=${OTA_ROOT:-$HOME/ota_zynqmp}
DEVICE=zcu104
case $PRODUCT in kv260*) DEVICE=kv260 ;; esac
T=$AOSP/out_amd_$PRODUCT
P=$T/target/product/$DEVICE
mkdir -p $T $OTA_ROOT || exit 1
exec > >(tee $T/a17_ota.log) 2>&1
fail() { echo "$*"; echo OTA_RC=1; exit 1; }

# AMD_ZCU104_PL := zcu104_vcu -> vcu, empty -> none
PL=$(sed -n 's/^AMD_[A-Z0-9]*_PL := *//p' $AOSP/vendor/amd/$DEVICE/kernel/pl.mk 2>/dev/null)
PL=${PL#${DEVICE}_}; PL=${PL:-none}
export BUILD_NUMBER=${BUILD_NUMBER:-$(date -u +%Y%m%d.%H%M%S)}
echo "== OTA package: $PRODUCT, PL design $PL, build $BUILD_NUMBER, start $(date)"

# The build date and number go into build.prop, but a changed number alone does not write it again: remove the old ones
# (without this an incremental build keeps the first build's date, and the board would not see a newer build)
export BUILD_DATETIME=$(date +%s)
[ ! -d $T/soong/.intermediates ] || find $T/soong/.intermediates/build/soong $T/soong/.intermediates/build/make \
    -name '*build.prop' -type f -delete 2>/dev/null

# the key the image was prepared with (step 3): the certificate in the tree has to belong to it
CERT=$AOSP/device/amd/common/security/ota.x509.pem
OTA_KEY=${OTA_KEY:-$HOME/.android-certs/ota}
unset A17_OTA_KEY
if [ "$OTA_KEY" = test ]; then
    echo "signed with AOSP's test key (OTA_KEY=test)"
elif [ -f $OTA_KEY.pk8 ]; then
    cmp -s $OTA_KEY.x509.pem $CERT || fail "the tree does not have the certificate of $OTA_KEY: run a17_3_prep_device.sh"
    export A17_OTA_KEY=$OTA_KEY
    echo "signed with $OTA_KEY"
elif [ -f $CERT ]; then
    fail "the image accepts only its own key, and $OTA_KEY.pk8 is not there"
else
    echo "signed with AOSP's test key"
fi

$SRC/a17_6_build.sh $PRODUCT cp4a userdebug otapackage || fail "build failed"
ZIP=$P/$PRODUCT-ota.zip
[ -f $ZIP ] || fail "no $ZIP"
grep -h "^ro.build.\(version.incremental\|version.release_or_preview_display\|date.utc\)=" $P/system/build.prop
ANDROID=$(sed -n 's/^ro.build.version.release_or_preview_display=//p' $P/system/build.prop)
python3 $SRC/ota/ota_publish.py $ZIP --product $PRODUCT --pl $PL --version $BUILD_NUMBER --android "$ANDROID" --notes "$NOTES" \
    --root $OTA_ROOT --keep ${OTA_KEEP:-2} || fail "not published"
rm -f $ZIP      # published: a second copy only takes space
echo OTA_RC=0