# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# ZCU104 part of a17_5_bootfw.sh (sourced): SD-card BOOT.BIN, FSBL from the zcu102 BSP with the ZCU104 psu_init of
# an XSA, optional PL bitstream.
#   FSBL psu_init from the XSA (scripts/zcu104_pl.conf ZCU104_PL_XSA, default device/amd/bootfw/xsa/zcu104_vcu.xsa):
#   PS setup incl. PS DDR4-2400. The plain Vivado 2025.2 board preset (DDR4-2133 timings) hangs the FSBL in the PS
#   DDR PHY training until its 100 s watchdog resets the board.
#   U-Boot: xilinx_zynqmp_virt_defconfig + device/amd/bootfw/uboot_android.config (bootstd Android bootmeth, A/B,
#   fastboot; its boot command: Android on the SD card or the M.2 SATA SSD)
#   U-Boot DTB: the kernel's zynqmp-zcu104-revC.dtb from a17_4_kernel.sh <target> (out_amd_<target>/kernel)
# PL configuration (2nd argument of a17_5_bootfw.sh, else ZCU104_PL of zcu104_pl.conf; the environment overrides the
# file): zcu104_vcu takes psu_init from the XSA and the bitstream from bitstreams/zcu104_vcu.bit (else the XSA's;
# ZCU104_PL_BIT=<file>: another one), and the FSBL loads the PL; none = only its psu_init, no bitstream (PS only).
# zcu104_trd: AMD's TRD XSA (which you download from AMD, see below) gives the bitstream and the PL-facing psu_init
# registers, the zcu104_vcu XSA the PS setup (ZCU104_PSU_XSA). The kernel's dtb must match (a17_4, same setting).

board_config() {
    [ -n "${ZCU104_PL+set}" ] || . $SRC/zcu104_pl.conf
    # the 2nd argument of a17_5_bootfw.sh: another PL configuration than zcu104_pl.conf's ("none" = no bitstream), with
    # that configuration's default XSA (XSA=... overrides)
    if [ -n "$PL_ARG" ]; then
        [ "$PL_ARG" = none ] && PL_ARG=
        [ "$PL_ARG" = "$ZCU104_PL" ] || { ZCU104_PL_XSA=; ZCU104_PSU_XSA=; }
        ZCU104_PL=$PL_ARG
    fi
    case "$ZCU104_PL" in ""|zcu104_vcu|zcu104_trd) ;; *) echo "PL configuration $ZCU104_PL: none, zcu104_vcu or zcu104_trd"; exit 1 ;; esac
    PL=$ZCU104_PL
    # the kernel's device tree (a17_4_kernel.sh) must be the same design's
    local K=$AOSP/vendor/amd/zcu104/kernel/pl.mk
    if [ -f $K ] && [ "$(sed -n 's/^AMD_ZCU104_PL := *//p' $K)" != "$PL" ]; then
        echo "PL configuration '$PL' differs from the kernel's ($(cat $K)): a17_4_kernel.sh $TARGET with the same ZCU104_PL first"
        exit 1
    fi
    # psu_init (and with a PL design the bitstream) from the design's XSA; empty ZCU104_PL_XSA / ZCU104_PSU_XSA = the
    # configuration's defaults in device/amd/bootfw/xsa
    case "$PL" in
      zcu104_trd) XSA=${XSA:-${ZCU104_PL_XSA:-$TOP/bootfw/xsa/zcu104_ROI_HDMI.xsa}}
                  # the TRD's own psu_init (Vivado 2020.2, PS DDR4-2133 timings) hangs the FSBL in the DDR PHY training
                  ZCU104_PSU_XSA=${ZCU104_PSU_XSA:-$TOP/bootfw/xsa/zcu104_vcu.xsa} ;;
      *)          XSA=${XSA:-${ZCU104_PL_XSA:-$TOP/bootfw/xsa/zcu104_vcu.xsa}} ;;
    esac
    # zcu104_trd: AMD's TRD design is not redistributable (AMD licence, HDMI cores under a hardware evaluation licence):
    # everyone downloads it from AMD
    if [ ! -f "$XSA" ] && [ "$PL" = zcu104_trd ]; then
        cat <<EOF
no TRD XSA at $XSA
ZCU104_PL=zcu104_trd needs AMD's ZCU104 VCU HDMI ROI TRD 2020.2 design, downloaded from AMD (AMD account):
  https://www.xilinx.com/member/forms/download/xef.html?filename=rdf0428-zcu104-vcu-hdmi-roi-2020-2.zip
  (wiki: Zynq UltraScale+ MPSoC ZCU104 VCU HDMI ROI 2020.2). From the zip copy only
  rdf0428-zcu104-vcu-hdmi-roi-2020-2/pl/prebuild/zcu104_ROI_HDMI.xsa to the path above (or set ZCU104_PL_XSA in
  zcu104_pl.conf). BOOT.BIN gets the bitstream inside that XSA; do not use image/bootfiles/system.bit (DPU build).
EOF
        exit 1
    fi
    XSA=$(readlink -f $XSA)
    [ -f "$XSA" ] || { echo "no XSA $XSA"; exit 1; }
    # Boot header UDF (bootgen allows 40 bytes): the PL name without a repeated "zcu104_" (zcu104_vcu -> vcu)
    PLTAG=${PL:-generic}; PLTAG=${PLTAG#zcu104_}
    Version=zcu104-aosp17-$PLTAG-v$Release-$(date +%Y%m%d)
    DTB=zynqmp-zcu104-revC.dtb
    PMUFW_CFLAGS="-Os -flto -ffat-lto-objects"
    # TF-A console UART0 (cadence)
    TFA_CONSOLE=cadence
    UBOOT_DEFCONFIG=xilinx_zynqmp_virt_defconfig
    UBOOT_FRAGMENTS=
    UBOOT_ON=
    UBOOT_OFF=
    MAX_BOOTBIN=
    echo "ZCU104: PL configuration '${PL:-none}', XSA $XSA"
}

# after the sources are copied: the XSA unpacked, the bitstream picked
board_prepare() {
    mkdir -p $B/xsa
    unzip -q -o $XSA -d $B/xsa
    [ -f $B/xsa/psu_init.c ] || { echo "no psu_init.c in $XSA"; exit 1; }
    BIT=
    if [ -n "$PL" ]; then
        # the prebuilt bitstream of the design (bitstreams/<PL>.bit, next to a17_5 or one folder up) by default, else
        # the one inside the XSA; ZCU104_PL_BIT=<file> picks another one
        local XBIT=$(ls $B/xsa/*.bit 2>/dev/null | head -1) b
        for b in "$ZCU104_PL_BIT" $SRC/bitstreams/$PL.bit $SRC/../bitstreams/$PL.bit; do
            [ -n "$b" ] && [ -f "$b" ] && { BIT=$(readlink -f $b); break; }
        done
        [ -n "$ZCU104_PL_BIT" ] && [ "$BIT" != "$(readlink -f $ZCU104_PL_BIT)" ] && { echo "no ZCU104_PL_BIT $ZCU104_PL_BIT"; exit 1; }
        BIT=${BIT:-$XBIT}
        [ -n "$BIT" ] || { echo "PL configuration $PL: no bitstream in bitstreams/ or in $XSA (write_hw_platform -include_bit)"; exit 1; }
        echo "PL bitstream: $BIT ($(stat -c %s $BIT) bytes)"
        # psu_init comes from the XSA: a bitstream of another build may not match its PL clocks and interfaces
        if [ -n "$XBIT" ] && [ "$BIT" != "$XBIT" ] && ! cmp -s $BIT $XBIT; then
            echo "WARNING: $BIT is not the bitstream inside $XSA (psu_init is from that XSA: same build?)"
        fi
    fi
}

# FSBL: misc/zcu104 = misc/zcu102 BSP with the ZCU104 psu_init from the XSA and the board define switched to
# XPS_BOARD_ZCU104 (xfsbl_board.c: ZCU104 FMC VADJ via I2C0 instead of the ZCU102 I2C/USB code)
board_fsbl() {
    cd $B/embeddedsw/lib/sw_apps/zynqmp_fsbl
    cp -a misc/zcu102 misc/zcu104
    cp -f $B/xsa/psu_init.c $B/xsa/psu_init.h $B/xsa/psu_init_gpl.c $B/xsa/psu_init_gpl.h misc/zcu104/
    # ZCU104_PSU_XSA (zcu104_pl.conf; zcu104_trd: the zcu104_vcu XSA): the PS setup (DDR, PLLs, MIO, SerDes) from that
    # XSA instead, the PL-facing registers from the PL design's XSA: PL0 clock, AFI (HPC0/HP) and HPM fabric widths, EMIO
    # GPIO bank 5 (PL resets). Each register's writes in the PS XSA's psu_init get the PL XSA's values in order (same
    # count: GPIO_DATA_5 is the 3-write PL reset pulse in both), or the reset value when the PL XSA leaves a register
    # alone (AFIFM2 = HP0 at 128 bit). The DDR settings of the TRD's 2020.2 psu_init hang the FSBL (watchdog reset,
    # 2026-12-12).
    if [ -n "$PL" ] && [ -n "$ZCU104_PSU_XSA" ]; then
        local PSU_XSA=$(readlink -f $ZCU104_PSU_XSA)
        [ -f "$PSU_XSA" ] || { echo "no ZCU104_PSU_XSA $ZCU104_PSU_XSA"; exit 1; }
        echo "psu_init: PS setup from $PSU_XSA, PL registers from $XSA"
        mkdir -p $B/psu_xsa
        unzip -q -o $PSU_XSA 'psu_init*' -d $B/psu_xsa
        cp -f $B/psu_xsa/psu_init.c $B/psu_xsa/psu_init.h $B/psu_xsa/psu_init_gpl.c $B/psu_xsa/psu_init_gpl.h misc/zcu104/
        python3 - $B/xsa/psu_init.c misc/zcu104/psu_init.c misc/zcu104/psu_init_gpl.c <<'EOF'
import re, sys
# (register, mask, value when the PL XSA does not write it)
regs = [("CRL_APB_PL0_REF_CTRL_OFFSET", "0x013F3F07U", None),
        ("AFIFM0_AFIFM_RDCTRL_OFFSET", "0x00000003U", "0x00000000U"),
        ("AFIFM0_AFIFM_WRCTRL_OFFSET", "0x00000003U", "0x00000000U"),
        ("AFIFM2_AFIFM_RDCTRL_OFFSET", "0x00000003U", "0x00000000U"),
        ("AFIFM2_AFIFM_WRCTRL_OFFSET", "0x00000003U", "0x00000000U"),
        ("FPD_SLCR_AFI_FS_OFFSET", "0x00000300U", None),
        ("GPIO_DATA_5_OFFSET", "0xFFFFFFFFU", None),
        ("GPIO_DIRM_5_OFFSET", "0xFFFFFFFFU", None),
        ("GPIO_MASK_DATA_5_MSW_OFFSET", "0xFFFF0000U", None),
        ("GPIO_OEN_5_OFFSET", "0xFFFFFFFFU", None)]
# reset values (in the mask) of registers a PS XSA may not write at all
reset = {"FPD_SLCR_AFI_FS_OFFSET": "0x00000200U"}
def pat(reg, mask):
    return re.compile(r"(PSU_Mask_Write\(\s*%s,\s*%s,\s*)(0x[0-9A-Fa-f]+U)\)" % (reg, mask))
pl = open(sys.argv[1]).read()
for f in sys.argv[2:]:
    s = open(f).read()
    for reg, mask, dflt in regs:
        new = [m[1] for m in pat(reg, mask).findall(pl)]
        if not new and dflt is not None:
            new = [dflt]
        n = len(pat(reg, mask).findall(s))
        # a register the PS XSA leaves at its reset value, which is also what the PL XSA writes: nothing to change
        # (zcu104_vcu's psu_init has no FPD AFI_FS write; reset 0xA00, the TRD's 0x200 in mask 0x300 is the same)
        if n == 0 and new and all(v == reset.get(reg) for v in new):
            print("psu_init PL: %-30s = %s  (reset value, not written in %s)" % (reg.replace("_OFFSET", ""), new[0], f.split("/")[-1]))
            continue
        if not new or n != len(new):
            sys.exit("psu_init PL: %s %s written %d times in the PL XSA, %d times in %s" % (reg, mask, len(new), n, f))
        it = iter(new)
        s = pat(reg, mask).sub(lambda m: "%s%s)" % (m.group(1), next(it)), s)
        print("psu_init PL: %-30s = %s  (%s)" % (reg.replace("_OFFSET", ""), " ".join(new), f.split("/")[-1]))
    open(f, "w").write(s)
EOF
    fi
    # PS clocks to the XCZU7EV -2 limits (DS925: APU 1333 MHz, GPU 600 MHz; user 2026-12-10), as the K26 SOM's psu_init
    # (u-boot board/xilinx/zynqmp/zynqmp-sm-k26-revA): the XSA has the board-preset 1200 / 500 MHz.
    #   APLL FBDIV 72 -> 80 (33.333 MHz x 80 = 2666.7 MHz VCO, /2 = 1333.3 MHz, ACPU = APLL/1; same APLL_CFG loop values)
    #   GPU_REF IOPLL_TO_FPD/1 (500) -> DPLL/2 = 600 MHz (DPLL 1200 MHz, also the DDR PLL: only its output is shared)
    #   GDMA APLL/2 (would be 667) -> DPLL/2 = 600 MHz, DPDMA APLL/2 -> APLL/3 = 444 MHz (both as the K26)
    # The kernel's OPP table follows (kernel/patches/0005). Each value must match the XSA's, else the step fails.
    python3 - misc/zcu104/psu_init.c misc/zcu104/psu_init_gpl.c <<'EOF'
import re, sys
edits = [("CRF_APB_APLL_CTRL_OFFSET", "0x00717F00U", "0x00014800U", "0x00015000U"),
         ("CRF_APB_GPU_REF_CTRL_OFFSET", "0x07003F07U", "0x07000100U", "0x07000203U"),
         ("CRF_APB_GDMA_REF_CTRL_OFFSET", "0x01003F07U", "0x01000200U", "0x01000203U"),
         ("CRF_APB_DPDMA_REF_CTRL_OFFSET", "0x01003F07U", "0x01000200U", "0x01000300U")]
for f in sys.argv[1:]:
    s = open(f).read()
    for reg, mask, old, new in edits:
        pat = re.compile(r"(PSU_Mask_Write\(\s*%s,\s*%s,\s*)%s\)" % (reg, mask, old))
        s, n = pat.subn(r"\g<1>%s)" % new, s)
        if n != 1:
            sys.exit("psu_init clocks: %s %s=%s found %d times in %s (XSA changed?)" % (reg, mask, old, n, f))
    open(f, "w").write(s)
print("psu_init clocks: APU 1333 MHz, GPU 600 MHz, GDMA 600 MHz, DPDMA 444 MHz")
EOF
    # SD1 stays SD 2.0 (3.3 V, 50 MHz, ~22 MB/s): the ZCU104's SD level shifter (MAX13035E, U145) has fixed rails and
    # passes only DAT0-3/CMD/CLK, so UHS is not possible on this board.
    sed -i 's/^#define XPS_BOARD_ZCU102$/#define XPS_BOARD_ZCU104/' misc/zcu104/a53/xparameters.h misc/zcu104/r5/xparameters.h
    grep -q '^#define XPS_BOARD_ZCU104$' misc/zcu104/a53/xparameters.h || { echo "FSBL: board define not switched"; exit 1; }
    # ZCU102 PS DDR is a SODIMM (FSBL configures it from the SPD); the ZCU104 PS DDR4 is soldered down and set up
    # by psu_init alone. Left on, the FSBL fails with XFSBL_DDR_INIT_FAILED (seen on the board 2026-12-08).
    sed -i '/^#define XPAR_DYNAMIC_DDR_ENABLED$/d' misc/zcu104/a53/xparameters.h misc/zcu104/r5/xparameters.h
    ! grep -q 'XPAR_DYNAMIC_DDR_ENABLED' misc/zcu104/a53/xparameters.h || { echo "FSBL: dynamic DDR still on"; exit 1; }
    # FSBL board init off (xfsbl_board.c is all under XFSBL_BOARD_IIC0_CONFIG; XFsbl_BoardInit then returns success):
    # the ZCU104 regulators keep their power-on (NVM) settings. With XPS_BOARD_ZCU104 the FSBL reads an FMC VADJ record
    # and reprograms IRPS5401 0x44 page 3 (VADJ_FMC: VOUT_MODE, voltage, OV/UV limits; fault responses latch off) on
    # every boot, over XIICPS_0 = PS I2C0 (0xFF020000) in the zcu102 BSP copy. The board I2C is I2C1 (MIO 16-17):
    # - a design with I2C0 on EMIO sends those writes to an unconnected bus, i.e. nothing happens;
    # - zcu104_vcu (board preset) has no I2C0: psu_init leaves it in reset and the FSBL's first access hung the bus
    #   (watchdog reset, then XFSBL_ERROR_SYSTEM_WDT_RESET, 2026-12-14);
    # - with XIICPS_0 moved to I2C1 the writes reached the regulator: VADJ 1.2 V with OV/IOUT warnings latched, and the
    #   next Linux reboot powered the board off (2026-12-14).
    # Nothing here needs VADJ (no FMC card, no PL pins), so the FSBL does not touch the board.
    sed -i 's|^#define XFSBL_BOARD_IIC0_CONFIG$|/* #define XFSBL_BOARD_IIC0_CONFIG: off, a17_5_bootfw.sh (no board I2C setup) */|' src/xfsbl_board.h
    ! grep -q '^#define XFSBL_BOARD_IIC0_CONFIG$' src/xfsbl_board.h || { echo "FSBL: board I2C config still on"; exit 1; }
    echo "FSBL: board init (I2C regulator setup) off"
    # fit the OCM: SD boot only, no NAND/QSPI boot; no bitstream support without a PL design
    #sed -i -E 's/^(#define FSBL_(NAND|QSPI|BS)_EXCLUDE_VAL[[:space:]]+)\(0U\)/\1(1U)/' src/xfsbl_config.h
    #[ $(grep -cE '^#define FSBL_(NAND|QSPI|BS)_EXCLUDE_VAL[[:space:]]+\(1U\)' src/xfsbl_config.h) = 3 ] || { echo "FSBL: exclude switches not set"; exit 1; }
    local EXCL NEXCL
    if [ -n "$PL" ]; then EXCL="NAND|QSPI"; NEXCL=2; else EXCL="NAND|QSPI|BS"; NEXCL=3; fi
    sed -i -E "s/^(#define FSBL_($EXCL)_EXCLUDE_VAL[[:space:]]+)\(0U\)/\1(1U)/" src/xfsbl_config.h
    [ $(grep -cE '^#define FSBL_(NAND|QSPI|BS)_EXCLUDE_VAL[[:space:]]+\(1U\)' src/xfsbl_config.h) = $NEXCL ] || { echo "FSBL: exclude switches not set"; exit 1; }
    cd src
    # FSBL_DEBUG prints fit only with the excludes above (with NAND/QSPI/BS the OCM overflowed by 11.6 KB)
    make BOARD=zcu104 PROC=a53 A53_STATE=64 "ECFLAGS=-march=armv8-a -DARMA53_64 -Os -flto -ffat-lto-objects -DFSBL_DEBUG"
    cp fsbl.elf $I/fsbl.elf
}

# U-Boot: before the defconfig (environment files), after it (.config edits), after the build (checks)
board_uboot_env() { :; }
board_uboot_config() { :; }
board_uboot_check() { :; }
# U-Boot DTB = the kernel's, unchanged (USB0 is a host-only port on the ZCU104: no fastboot over USB, Ethernet only).
board_dtb_check() { :; }

board_done() {
    if [ -n "$BIT" ]; then
        echo "ZCU104 boot firmware with the $PL bitstream: $DEST/BOOT.BIN (SD card FAT partition); next: a17_6_build.sh $TARGET"
    else
        echo "ZCU104 generic boot firmware: $DEST/BOOT.BIN (SD card FAT partition, no bitstream); next: a17_6_build.sh $TARGET"
    fi
}
