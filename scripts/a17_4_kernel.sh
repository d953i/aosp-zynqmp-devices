#!/bin/bash
# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Kernel for an AMD AOSP 17 target: Google's Android common kernel android17-6.18 (vendor/amd/kernel_common, local
# manifest), the base NXP also builds their i.MX Android kernels on. Not a GKI build: ZynqMP has no GKI
# vendor modules, so config = gki_defconfig + AOSP android-base.config (kernel/configs/c/android-6.18) +
# kernel/zynqmp_android.config (ARCH_ZYNQMP and the board drivers built in, from mainline), one Image, no modules.
# Toolchain = the kernel's own pins (bazel/constants.scl): clang CLANG_VERSION from AOSP's prebuilts/clang, Rust
# RUSTC_VERSION (+ library sources), bindgen and pahole from vendor/amd/kernel_prebuilts (Google's kernel manifest); plain
# `make LLVM=1` with RUSTC/BINDGEN/RUST_LIB_SRC instead of Kleaf/Bazel. Rust is needed: ashmem, binder etc.
# Build output in out_amd_<target>/kernel; installs the files that go into the images:
#   zcu104*: vendor/amd/zcu104/kernel/Image (+ Image.lz4) + dtb/generic/zynqmp-zcu104-revC.dtb + pl.mk
#   kv260*:  vendor/amd/kv260/kernel/Image (+ Image.lz4) + dtb/<both KV260 SOM + carrier DTBs, see below> + pl.mk
# Our kernel changes: device/amd/kernel/files/<tree path> = files added to the kernel, device/amd/kernel/patches/*.patch
# = changes to kernel files; the tree is reset to its manifest revision and they are applied again on every run.
# Output on the terminal and in out_amd_<target>/a17_kernel.log (last line KERNEL_RC=<rc>; exit status 0 = success).
# Usage: device/amd/scripts/a17_4_kernel.sh [target, default zcu104]
#        (env: AOSP, default the tree this script is in; JOBS, default 4 so an AOSP build can run alongside)

SRC=$(cd $(dirname $0); pwd)
TOP=$(cd $SRC/..; pwd)
TARGET=${1:-zcu104}
AOSP=${AOSP:-$(cd $TOP/../..; pwd)}
case $TARGET in kv260*) BOARD=kv260 ;; zcu104*) BOARD=zcu104 ;; *) echo "unknown target $TARGET"; exit 1 ;; esac
# ZCU104 PL design (zcu104_pl.conf; the environment overrides it): picks the installed device tree
[ -n "${ZCU104_PL+set}" ] || . $SRC/zcu104_pl.conf
case "$ZCU104_PL" in ""|zcu104_vcu|zcu104_trd) ;; *) echo "ZCU104_PL=$ZCU104_PL: empty, zcu104_vcu or zcu104_trd"; exit 1 ;; esac
# KV260 PL design (kv260_pl.conf; the environment overrides it): the installed device trees + pl.mk
[ -n "${KV260_PL+set}" ] || . $SRC/kv260_pl.conf
case "$KV260_PL" in ""|kv260_plc) ;; *) echo "KV260_PL=$KV260_PL: empty or kv260_plc"; exit 1 ;; esac
# kernel config fragments: ours, plus the PL video drivers of AMD's HDMI TRD (linux-xlnx / hdmi-modules, imported by
# kernel/xlnx_import.sh) with ZCU104_PL=zcu104_trd
FRAGS=$TOP/kernel/zynqmp_android.config
[ "$ZCU104_PL" = zcu104_trd ] && FRAGS="$FRAGS $TOP/kernel/zynqmp_trd.config"
# KV260 with the kv260_plc PL design: its camera drivers
[ "$BOARD:$KV260_PL" = kv260:kv260_plc ] && FRAGS="$FRAGS $TOP/kernel/zynqmp_kv260_cam.config"
KSRC=$AOSP/vendor/amd/kernel_common
KP=$AOSP/vendor/amd/kernel_prebuilts
JOBS=${JOBS:-4}
[ -f $KSRC/Makefile ] || { echo "no kernel source in $KSRC: repo sync first"; exit 1; }
# toolchain pins of this kernel version
pin() { sed -n "s/^$1=\"\(.*\)\"/\1/p" $KSRC/bazel/constants.scl; }
CLANG=${KCLANG:-$AOSP/prebuilts/clang/host/linux-x86/clang-$(pin CLANG_VERSION)}
RUST=$KP/rust-toolchain/$(pin RUSTC_VERSION)
BINDGEN=$KP/clang-tools/linux-x86/bin/bindgen
# pahole for BTF (gki_defconfig DEBUG_INFO_BTF): Google's; Ubuntu 24.04's 1.25 fails on 6.18 ("Reached the limit of
# per-CPU variables: 4096", 2026-12-09)
PAHOLE=$KP/build-tools/linux_musl-x86/bin/pahole
[ -x $PAHOLE ] || { echo "no pahole at $PAHOLE (vendor/amd/kernel_prebuilts/build-tools)"; exit 1; }
[ -x $CLANG/bin/clang ] || { echo "no clang at $CLANG"; exit 1; }
[ -x $RUST/bin/rustc ] || { echo "no rustc at $RUST (vendor/amd/kernel_prebuilts/rust-toolchain)"; exit 1; }
[ -d $RUST/lib/rustlib/src/rust/library ] || { echo "no Rust library sources in $RUST"; exit 1; }
[ -x $BINDGEN ] || { echo "no bindgen at $BINDGEN (vendor/amd/kernel_prebuilts/clang-tools)"; exit 1; }
T=$AOSP/out_amd_$TARGET
OUT=$T/kernel
mkdir -p $OUT
touch $T/.out-dir   # Soong's marker for an out dir: its file finder skips it
L=$T/a17_kernel.log

# the kernel tree starts clean on every run: back to the manifest revision (repo's $REPO_LREV), our files and
# patches dropped, then copied/applied again (a changed patch is picked up; the build output is in $OUT, outside)
REPO=$(command -v repo || echo $HOME/bin/repo)
(cd $AOSP && $REPO forall vendor/amd/kernel_common -c 'git reset -q --hard $REPO_LREV && git clean -qfd -e .find-ignore') ||
    { echo "kernel tree reset failed"; exit 1; }
cp -rf $TOP/kernel/files/. $KSRC/
for p in $TOP/kernel/patches/*.patch; do
    [ -f $p ] || continue
    echo "kernel: $(basename $p)"
    git -C $KSRC apply $p || { echo "patch failed: $p"; exit 1; }
done
export PATH=$CLANG/bin:$RUST/bin:$PATH
# bindgen loads libclang: the one of the same clang
export LIBCLANG_PATH=$CLANG/lib
# Rust writes absolute source paths into the Image (panic locations): keep them relative to the source trees, as
# -fmacro-prefix-map does for C in the kernel's Makefile (2026-12-22, published images)
export KRUSTFLAGS="${KRUSTFLAGS:-} --remap-path-prefix=$KSRC/= --remap-path-prefix=$RUST/=rust/"
MK="make -C $KSRC O=$OUT ARCH=arm64 LLVM=1 RUSTC=$RUST/bin/rustc BINDGEN=$BINDGEN PAHOLE=$PAHOLE
    RUST_LIB_SRC=$RUST/lib/rustlib/src/rust/library -j$JOBS"
BASE=$AOSP/kernel/configs/c/android-6.18/android-base.config

{
  echo "== kernel $(make -s -C $KSRC kernelversion 2>/dev/null) ($(git -C $KSRC rev-parse --short HEAD)) for $TARGET," \
       "clang $(basename $CLANG), rustc $(basename $RUST), start $(date)"
  $MK gki_defconfig || exit 1
  $KSRC/scripts/kconfig/merge_config.sh -m -O $OUT $OUT/.config $BASE $FRAGS || exit 1
  $MK olddefconfig || exit 1
  # gki_defconfig compresses the debug info with zstd; gendwarfksyms (MODVERSIONS) reads it through the host's libdw,
  # and elfutils reads zstd sections only from 0.189 (Ubuntu 24.04: 0.190; 22.04: 0.186 -> "dwarf_get_units failed:
  # no debugging information?" on rust/core.o, 2026-12-16): zlib on such hosts (debug sections of vmlinux only)
  LIBELF=$(pkg-config --modversion libelf 2>/dev/null)
  if [ -n "$LIBELF" ] && [ "$(printf '%s\n' 0.189 $LIBELF | sort -V | head -1)" != 0.189 ]; then
    echo "host libelf $LIBELF < 0.189 (no zstd): kernel debug info compressed with zlib"
    $KSRC/scripts/config --file $OUT/.config -d DEBUG_INFO_COMPRESSED_ZSTD -e DEBUG_INFO_COMPRESSED_ZLIB
    $MK olddefconfig || exit 1
  fi
  # fragment options that did not survive (missing symbol or unmet dependency): reported, and fatal for our own
  # fragment (names can have lower case, e.g. I2C_MUX_PCA954x). RUST must: without a working rustc/bindgen Kconfig
  # drops it silently and ashmem with it
  for f in $BASE $FRAGS; do
    grep -E '^CONFIG_[A-Za-z0-9_]+=' $f | while read l; do grep -qx "$l" $OUT/.config || echo "not set: $l ($(basename $f))"; done
  done | tee $OUT/a17_config_dropped.txt
  ! grep -qE "\((zynqmp_android|zynqmp_trd|zynqmp_kv260_cam).config\)" $OUT/a17_config_dropped.txt ||
      { echo "zynqmp_android.config options dropped by Kconfig (add their dependencies)"; echo KERNEL_RC=1; exit 1; }
  grep -qx 'CONFIG_RUST=y' $OUT/.config && grep -qx 'CONFIG_ASHMEM=y' $OUT/.config ||
      { echo "CONFIG_RUST/ASHMEM off: rustc/bindgen not usable ($MK rustavailable)"; $MK rustavailable; echo KERNEL_RC=1; exit 1; }
  # Image.lz4 goes into boot.img (U-Boot's Android bootmeth decompresses it to kernel_addr_r): ~1/3 of the 45 MB
  # Image to read from the SD card at boot (2026-12-10 boot profile). Image is kept next to it (debugging).
  # LZ4 *frame* format with independent blocks (lz4 CLI default): the kernel's own "make Image.lz4" writes the legacy
  # format (lz4 -l, magic 184c2102), which U-Boot's Android bootmeth does not recognize: it copied the compressed data
  # as the kernel and the CPU took a Synchronous Abort at "Starting kernel" (2026-12-10).
  $MK Image dtbs || { echo KERNEL_RC=1; exit 1; }
  K=$AOSP/vendor/amd/$BOARD/kernel
  mkdir -p $K
  lz4 -9 -f $OUT/arch/arm64/boot/Image $OUT/arch/arm64/boot/Image.lz4f || { echo KERNEL_RC=1; exit 1; }
  [ "$(xxd -l 4 -p $OUT/arch/arm64/boot/Image.lz4f)" = 04224d18 ] || { echo "Image.lz4f is not LZ4 frame format"; echo KERNEL_RC=1; exit 1; }
  cp -f $OUT/arch/arm64/boot/Image $K/
  cp -f $OUT/arch/arm64/boot/Image.lz4f $K/Image.lz4
  case $BOARD in
    # ZCU104: the dtb of the PL design under the usual name
    zcu104) mkdir -p $K/dtb/generic
            case "$ZCU104_PL" in
              # zcu104_vcu design (stock ZCU104: VCU + rgba2nv12 + 8-plane compositor, no PL pins; patch 0025)
              zcu104_vcu) D=zynqmp-zcu104-revC-vcu.dtb ;;
              # AMD's VCU HDMI ROI TRD (VCU, HDMI TX/RX, video pipeline; kernel/files, patch 0012)
              zcu104_trd) D=zynqmp-zcu104-revC-trd.dtb ;;
              *)          D=zynqmp-zcu104-revC.dtb ;;
            esac
            echo "ZCU104_PL=$ZCU104_PL: device tree $D"
            cp -f $OUT/arch/arm64/boot/dts/xilinx/$D $K/dtb/generic/zynqmp-zcu104-revC.dtb
            # the same switch for the Android build (device/amd/zcu104: Codec2 V4L2 service with the VCU, HDMI input app)
            echo "AMD_ZCU104_PL := $ZCU104_PL" > $K/pl.mk ;;
    # KV260: both SOMs; vendor_boot's dtb area gets them in name order, 0 = production SOM (sm, eMMC),
    # 1 = starter-kit SOM (smk); the QSPI U-Boot picks one from the SOM EEPROM (bootfw/kv260/uboot_android.config).
    # KV260_PL=kv260_plc: the trees with the PL design's overlays (-plc, patch 0056) under the plain names
    kv260)  rm -rf $K/dtb; mkdir -p $K/dtb
            S=; [ -n "$KV260_PL" ] && S=-${KV260_PL#kv260_}
            echo "KV260_PL=$KV260_PL: device trees zynqmp-{sm,smk}-k26-revA-sck-kv-g-revB$S.dtb"
            for som in sm smk; do
              cp -f $OUT/arch/arm64/boot/dts/xilinx/zynqmp-$som-k26-revA-sck-kv-g-revB$S.dtb \
                    $K/dtb/zynqmp-$som-k26-revA-sck-kv-g-revB.dtb || { echo KERNEL_RC=1; exit 1; }
            done
            # the same switch for the Android build (device/amd/kv260: Codec2 V4L2 service, cameras)
            echo "AMD_KV260_PL := $KV260_PL" > $K/pl.mk ;;
  esac
  ls -la $OUT/arch/arm64/boot/Image $OUT/arch/arm64/boot/Image.lz4f
  echo "== done $(date)"
  echo KERNEL_RC=0
} 2>&1 | tee $L
grep -q "^KERNEL_RC=0$" $L
