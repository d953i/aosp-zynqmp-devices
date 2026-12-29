#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Test on the host where the OTAUpdate app takes packages from, and its record of the slots: test_package_url.sh (needs a JDK; default the AOSP tree's)
D=$(cd $(dirname $0); pwd)
S=$D/../device/amd/common/shared/apps/updater/src/com/amd/updater
[ -d $S ] || S=$D/../../common/shared/apps/updater/src/com/amd/updater     # in the public repo
J=$(command -v javac) || J=$(ls -d ${AOSP:-$HOME/aosp17_zynqmp}/prebuilts/jdk/jdk*/linux-x86/bin/javac | tail -1)
T=$(mktemp -d); trap "rm -rf $T" EXIT
$J -d $T $S/PackageUrl.java $S/Slots.java $D/PackageUrlTest.java $D/SlotsTest.java &&
    $(dirname $J)/java -cp $T com.amd.updater.PackageUrlTest && $(dirname $J)/java -cp $T com.amd.updater.SlotsTest
