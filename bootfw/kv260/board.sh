# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# KV260 part of a17_5_bootfw.sh (sourced): BOOT.BIN for the KV260's QSPI (Image A or B; its boot mode is QSPI, the boot
# ROM never reads the SD card), no bitstream (CPU only). The Kria SOM pieces as AMD's meta-kria and AMD's KV260 Boot FW:
#   FSBL     BOARD=som (misc/som: K26 psu_init with PS DDR4 4 GB, APU 1333 / GPU 600 MHz, UART1; its PM configuration
#            gives the A53 SD0 = the production SOM's eMMC)
#   PMU fw   -DK26_SOM (error management, over-temperature shutdown, dynamic MIO, SOM shutdown pin)
#   TF-A     console UART1 (cadence1)
#   U-Boot   xilinx_zynqmp_kria_defconfig + bootfw/uboot_android.config + bootfw/kv260/uboot_android.config (Android on
#            the SD card = mmc 1, else Kria's own boot command: an Ubuntu card still boots), Kria's environment
#            (zynqmp_kria.env) with its bootcmd renamed kria_bootcmd
#   U-Boot DTB  the kernel's zynqmp-<SOM>-k26-revA-sck-kv-g-revB.dtb from a17_4_kernel.sh kv260
# KV260_SOM: sm (default; production SOM SM-K26-..., with eMMC) or smk (starter-kit SOM SMK-K26-..., no eMMC). Only the
# U-Boot DTB differs; Android's kernel picks its DTB itself (bootfw/kv260/uboot_android.config).
# Writing BOOT.BIN to QSPI Image A or B: from Kria Ubuntu on the board with AMD's xmutil bootfw_update (image_update),
# or from U-Boot (sf probe; sf erase/write at Image A 0x200000 / Image B 0xF80000). The other image keeps AMD's
# firmware as a fallback.
# PL configuration (2nd argument): none in this release, the KV260 runs CPU only (the PL is not configured at boot).
board_config() {
    case "${PL_ARG:-none}" in none) ;; *) echo "KV260: no PL configuration in this release (CPU only): $PL_ARG"; exit 1 ;; esac
    PL=
    KV260_SOM=${KV260_SOM:-sm}
    case $KV260_SOM in sm|smk) ;; *) echo "KV260_SOM=$KV260_SOM: sm (production SOM) or smk (starter-kit SOM)"; exit 1 ;; esac
    DTB=zynqmp-$KV260_SOM-k26-revA-sck-kv-g-revB.dtb
    # boot header user field (40 bytes): image_update -p / xmutil bootfw_status show it as "Revision Info"
    Version=kv260-aosp17-$KV260_SOM-v$Release-$(date +%Y%m%d)
    PMUFW_CFLAGS="-Os -flto -ffat-lto-objects -DK26_SOM"
    TFA_CONSOLE=cadence1
    UBOOT_DEFCONFIG=xilinx_zynqmp_kria_defconfig
    UBOOT_FRAGMENTS=$TOP/bootfw/kv260/uboot_android.config
    UBOOT_ON="CMD_BCB ENV_IS_NOWHERE USE_PREBOOT"
    UBOOT_OFF="ENV_IS_IN_SPI_FLASH ENV_IS_IN_FAT NET_LWIP"
    # QSPI Image A/B are 13 MB (0xD00000) each
    MAX_BOOTBIN=$((0xD00000))
    echo "KV260: SOM $KV260_SOM, CPU only (no PL configuration)"
}

board_prepare() { BIT=; }

board_fsbl() {
    cd $B/embeddedsw/lib/sw_apps/zynqmp_fsbl/src
    make BOARD=som PROC=a53 A53_STATE=64 "ECFLAGS=-march=armv8-a -DARMA53_64 -Os -flto -ffat-lto-objects -DFSBL_DEBUG"
    cp fsbl.elf $I/fsbl.elf
}

# Kria's environment: its bootcmd becomes kria_bootcmd (the Android boot command falls back to it), its preboot
# without "usb start" (boot time; usb_boot starts USB itself), autoboot delay 1 s as the ZCU104. The production SOM's
# boot menu (bootmenu_0 = default after bootmenu_delay) starts with "SD Boot" instead of "eMMC Boot": the environment
# saved in QSPI is not loaded (bootfw/kv260/uboot_android.config), and with eMMC first an Ubuntu SD card stopped at
# "Couldn't find partition mmc 0:1" on a SOM with an empty eMMC. eMMC Boot stays in the menu.
board_uboot_env() {
    local E=board/xilinx/zynqmp/zynqmp_kria.env
    sed -i -e 's/^bootcmd=/kria_bootcmd=/' -e 's/^\(preboot=.*\); usb start$/\1/' -e 's/^bootdelay=.*/bootdelay=1/' \
        -e 's/^bootmenu_0=eMMC Boot=run som_mmc_boot$/bootmenu_1=eMMC Boot=run som_mmc_boot/' \
        -e 's/^bootmenu_1=SD Boot=run som_cc_boot$/bootmenu_0=SD Boot=run som_cc_boot/' $E
    grep -q '^kria_bootcmd=' $E && ! grep -q '^bootcmd=' $E || { echo "U-Boot: Kria bootcmd not renamed"; exit 1; }
    ! grep -q '^preboot=.*usb start' $E || { echo "U-Boot: Kria preboot still starts USB"; exit 1; }
    grep -q '^bootmenu_0=SD Boot=run som_cc_boot$' $E && grep -q '^bootmenu_1=eMMC Boot=run som_mmc_boot$' $E ||
        { echo "U-Boot: Kria boot menu not reordered (SD first)"; exit 1; }
    # USB0 (PM node 22) for Linux: the PMU firmware gives the APU a node only after "zynqmp pmufw node <id>" (U-Boot's
    # power domain driver does it when U-Boot itself uses the device, AMD's preboot "usb start"). Without it Linux
    # 6.18 got "domain9 request failed for node 22: -13", "set mux failed for pin 52", no USB. Run from board_setup
    # (preboot, every boot path) for the KV260 carrier, as Kria's kd240_setup does for the KD240.
    sed -i -e 's/^\(kd240_setup=.*\)$/\1\nkv260_setup=zynqmp pmufw node 22/' \
        -e 's/^\(if test ${card1_name} = SCK-KV-G; then \)run tpm_kv260; fi;\\$/\1run kv260_setup; run tpm_kv260; fi;\\/' $E
    grep -q '^kv260_setup=zynqmp pmufw node 22$' $E && grep -q 'SCK-KV-G; then run kv260_setup; run tpm_kv260; fi;' $E ||
        { echo "U-Boot: kv260_setup (USB0 PM node) not added to board_setup"; exit 1; }
}
# BINMAN_DTB="" as meta-kria's kria-common.cfg
board_uboot_config() { scripts/config --set-str BINMAN_DTB ""; }
board_uboot_check() { grep -q 'kria_bootcmd' .config || { echo "U-Boot: KV260 boot command not in .config"; exit 1; }; }

board_dtb_check() {
    echo "U-Boot DTB $DTB: mmc aliases $(fdtget -t s $I/system.dtb /aliases mmc0 2>/dev/null) / $(fdtget -t s $I/system.dtb /aliases mmc1 2>/dev/null)"
    fdtget -t s $I/system.dtb /aliases mmc1 | grep -q ff170000 || { echo "U-Boot DTB: mmc1 is not the SD card (sdhci1 ff170000)"; exit 1; }
}

board_done() {
    echo "KV260 boot firmware: $DEST/BOOT.BIN (QSPI Image A or B, no bitstream); next: a17_6_build.sh $TARGET"
}
