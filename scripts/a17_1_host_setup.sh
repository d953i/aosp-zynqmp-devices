#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# One-time host setup for the AOSP 17 AMD ZynqMP builds (Ubuntu 24.04). Safe to run again.
#   apt: python3-mako/venv (aospext), device-tree-compiler (fdtput, boot firmware),
#        gdisk/dosfstools/mtools (SD image), git/curl, libssl-dev/libelf-dev/libdw-dev (kernel host tools; dwarf.h for
#        gendwarfksyms, the module symbol versions of gki_defconfig). pahole for the kernel's BTF is Google's
#        (vendor/amd/kernel_prebuilts/build-tools): Ubuntu's dwarves 1.25 fails on 6.18.
#   repo tool in ~/bin (>= 2.74); the Python venv $AOSP/.venv in the AOSP tree (meson >= 1.4 + ninja + mako for
#   aospext / Mesa; shared by all targets, skipped by Soong's file scan)
# Not installed on purpose: gcc-multilib (breaks AMD Vitis/PetaLinux setups on the same host). No apt autoremove.
# Usage: device/amd/scripts/a17_1_host_setup.sh   (asks for the sudo password for apt; env: AOSP, default the tree
#        this script is in)

set -e
AOSP=${AOSP:-$(cd $(dirname $0)/../../..; pwd)}
sudo apt-get update
sudo apt-get install -y python3-mako python3-venv device-tree-compiler gdisk dosfstools mtools git curl \
    libssl-dev libelf-dev libdw-dev

mkdir -p ~/bin $AOSP
# repo launcher >= 2.74 in ~/bin/repo (repo 2.74 asks for it; Google's download URL still served 2.71 on
# 2026-12-09, so take it from the git-repo source at the release tag). The old one is kept as ~/bin/repo.<version>.
REPO_TAG=${REPO_TAG:-v2.74.1}
REPO_MIN=2.74
repo_ver() { sed -n 's/^VERSION = (\([0-9]*\), \([0-9]*\)).*/\1.\2/p' $1 2>/dev/null; }
have=$(repo_ver ~/bin/repo)
if [ -z "$have" ] || [ "$(printf '%s\n' $REPO_MIN $have | sort -V | head -1)" != $REPO_MIN ]; then
    curl -sSf "https://gerrit.googlesource.com/git-repo/+/refs/tags/$REPO_TAG/repo?format=TEXT" | base64 -d > /tmp/repo.$$
    new=$(repo_ver /tmp/repo.$$)
    [ -n "$new" ] && [ "$(printf '%s\n' $REPO_MIN $new | sort -V | head -1)" = $REPO_MIN ] ||
        { echo "repo launcher from $REPO_TAG has version '$new', need >= $REPO_MIN"; rm -f /tmp/repo.$$; exit 1; }
    [ -n "$have" ] && cp -f ~/bin/repo ~/bin/repo.$have
    install -m 755 /tmp/repo.$$ ~/bin/repo && rm -f /tmp/repo.$$
    echo "repo launcher ${have:-none} -> $new ($REPO_TAG)"
fi

V=$AOSP/.venv
[ -x $V/bin/python ] || python3 -m venv $V
touch $V/.find-ignore   # Soong's file finder skips folders holding this file
$V/bin/pip install -q "meson>=1.4" ninja mako pyyaml packaging

echo "repo:   $(~/bin/repo --version 2>/dev/null | head -1)"
echo "meson:  $($V/bin/meson --version), ninja: $($V/bin/ninja --version)"
df -h $AOSP | tail -1
echo "host ready; next: device/amd/scripts/a17_3_prep_device.sh"
