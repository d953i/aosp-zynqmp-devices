# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# KV260 part of a17_5_bootfw.sh (sourced): BOOT.BIN for the KV260's QSPI (Image A or B; its boot mode is QSPI, the boot
# ROM never reads the SD card), no bitstream (a PL design is on the SD card). The Kria SOM pieces as AMD's meta-kria and AMD's KV260 Boot FW:
#   FSBL     BOARD=som (misc/som: K26 psu_init with PS DDR4 4 GB, APU 1333 / GPU 600 MHz, UART1; its PM configuration
#            gives the A53 SD0 = the production SOM's eMMC)
#            (2026-12-18: the SOM psu_init actually has GPU 500 MHz and DDR4-2133; KV260_DDR2400=1, the default, makes
#            it DDR4-2400 + GPU 600 MHz, see board_fsbl)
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
#
# PL design (scripts/kv260_pl.conf, or the 2nd argument of a17_5_bootfw.sh; none = CPU only): the bitstream does not go
# into BOOT.BIN. With a PL design a17_5 also makes, in $DEST/pl:
#   pl.bin   the bitstream as bootgen boot image, for U-Boot's fpga load
#   pl.cmd   U-Boot script source: fpga load of pl.bin, the design's PS-PL interface widths (the AFI_FS and AFIFM
#            RD/WRCTRL writes of its psu_init, as read-modify-write) and amd_pl (the PL info for Android). The SOM
#            psu_init writes none of the widths: the reset values are 128 bit everywhere, and a 32-bit port left at
#            128 bit puts the data on the wrong byte lanes (the VCU registers then hang the CPU).
#   pl.scr   pl.cmd as U-Boot script image (mkimage)
# a17_7_sd_images.sh puts pl.bin + pl.scr on the card's FAT partition; the QSPI U-Boot sources pl.scr when it is there
# (bootfw/kv260/uboot_android.config). BOOT.BIN is the same for every PL design and for CPU only, unless
# KV260_FSBL_PL_WIDTHS=1 (the widths merged into the FSBL's psu_init, see below).
# Without a PL configuration $DEST/pl is removed (CPU-only card).
board_config() {
    PL=
    # the 2nd argument, else kv260_pl.conf (or KV260_PL from the environment, also an empty one)
    [ -n "${KV260_PL+set}" ] || . $SRC/kv260_pl.conf
    [ -n "$PL_ARG" ] && KV260_PL=$PL_ARG
    [ "$KV260_PL" = none ] && KV260_PL=
    case "$KV260_PL" in ""|kv260_plc) ;; *) echo "KV260 PL configuration $KV260_PL: none or kv260_plc"; exit 1 ;; esac
    if [ -n "$KV260_PL" ]; then
        PL=$KV260_PL
        KV260_PL_XSA=$(readlink -f ${KV260_PL_XSA:-$TOP/bootfw/xsa/$PL.xsa})
        [ -f "$KV260_PL_XSA" ] || { echo "KV260 PL configuration $PL: no XSA $KV260_PL_XSA (KV260_PL_XSA=<file>)"; exit 1; }
    fi
    KV260_SOM=${KV260_SOM:-sm}
    case $KV260_SOM in sm|smk) ;; *) echo "KV260_SOM=$KV260_SOM: sm (production SOM) or smk (starter-kit SOM)"; exit 1 ;; esac
    DTB=zynqmp-$KV260_SOM-k26-revA-sck-kv-g-revB.dtb
    # boot header user field (40 bytes): image_update -p / xmutil bootfw_status show it as "Revision Info"
    Version=kv260-aosp17-$KV260_SOM-v$Release-$(date +%Y%m%d)
    PMUFW_CFLAGS="-Os -flto -ffat-lto-objects -DK26_SOM"
    TFA_CONSOLE=cadence1
    UBOOT_DEFCONFIG=xilinx_zynqmp_kria_defconfig
    UBOOT_FRAGMENTS=$TOP/bootfw/kv260/uboot_android.config
    # + what pl.scr from the SD card needs (fpga load, setexpr with memory reads, source)
    UBOOT_ON="CMD_BCB ENV_IS_NOWHERE USE_PREBOOT CMD_FPGA FPGA_ZYNQMPPL CMD_SETEXPR CMD_SOURCE"
    UBOOT_OFF="ENV_IS_IN_SPI_FLASH ENV_IS_IN_FAT NET_LWIP"
    # QSPI Image A/B are 13 MB (0xD00000) each
    MAX_BOOTBIN=$((0xD00000))
    echo "KV260: SOM $KV260_SOM, PL design: ${PL:-none (CPU only)}${PL:+ ($KV260_PL_XSA), on the SD card (pl.bin + pl.scr)}"
}

board_prepare() {
    BIT=
    PL_BIT=
    [ -n "$PL" ] || return 0
    mkdir -p $B/xsa
    unzip -q -o $KV260_PL_XSA psu_init.c psu_init.h -d $B/xsa
    [ -f $B/xsa/psu_init.c ] && [ -f $B/xsa/psu_init.h ] || { echo "no psu_init.c/.h in $KV260_PL_XSA"; exit 1; }
    # the design's bitstream for pl.bin: KV260_PL_BIT, bitstreams/<PL>.bit, else the XSA's
    for b in "$KV260_PL_BIT" $TOP/bitstreams/$PL.bit; do
        [ -n "$b" ] && [ -f "$b" ] && { PL_BIT=$(readlink -f $b); break; }
    done
    if [ -z "$PL_BIT" ]; then
        local x=$(unzip -Z1 $KV260_PL_XSA | grep '\.bit$' | head -1)
        [ -n "$x" ] || { echo "PL configuration $PL: no bitstream in bitstreams/ or in $KV260_PL_XSA"; exit 1; }
        unzip -q -o $KV260_PL_XSA "$x" -d $B/xsa && PL_BIT=$B/xsa/$x
    elif [ "$(md5sum < $PL_BIT)" != "$(unzip -p $KV260_PL_XSA '*.bit' | md5sum)" ]; then
        echo "WARNING: $PL_BIT is not the bitstream of $KV260_PL_XSA (the widths come from that XSA's psu_init)"
    fi
    echo "PL bitstream: $PL_BIT"
}

board_fsbl() {
    # The widths go into pl.scr (SD card); KV260_FSBL_PL_WIDTHS=1 merges them into the FSBL instead
    if [ -n "$PL" ] && [ "${KV260_FSBL_PL_WIDTHS:-0}" = 1 ]; then
        python3 - $B/xsa/psu_init.c $B/embeddedsw/lib/sw_apps/zynqmp_fsbl/misc/som/psu_init.c $B/xsa/psu_init.h <<'EOF'
import re, sys
pl = open(sys.argv[1]).read()
som_f = sys.argv[2]
som = open(som_f).read()
plh = open(sys.argv[3]).read()
pat = re.compile(r"PSU_Mask_Write\(\s*((?:FPD|LPD)_SLCR_AFI_FS_OFFSET|AFIFM[0-5]_AFIFM_(?:RD|WR)CTRL_OFFSET),\s*(0x[0-9A-Fa-f]+U),\s*(0x[0-9A-Fa-f]+U)\);")
writes = pat.findall(pl)
if not writes:
    sys.exit("PL XSA psu_init: no AFI width writes")
if pat.search(som):
    sys.exit("SOM psu_init already writes AFI widths: merge by hand")
m = re.search(r"(unsigned long psu_afi_config\(void\)\n\{.*?)(\n\treturn 1;\n\})", som, re.S)
if not m:
    sys.exit("SOM psu_init: psu_afi_config not found")
add = "\n\t/* PS-PL interface widths of the PL design (a17_5_bootfw.sh bootfw/kv260/board.sh) */\n"
add += "".join("\tPSU_Mask_Write(%s, %s, %s);\n" % w for w in writes)
som = som[:m.end(1)] + add + som[m.end(1):]
# the SOM psu_init.h has no defines for these registers: the PL XSA's psu_init.h ones, ahead of psu_afi_config
defs = ""
for name in sorted(set(w[0] for w in writes)):
    d = re.search(r"^#define\s+%s\s+(\S+)" % name, plh, re.M)
    if not d:
        sys.exit("PL XSA psu_init.h: no #define %s" % name)
    defs += "#ifndef %s\n#define %s %s\n#endif\n" % (name, name, d.group(1))
i = som.index("unsigned long psu_afi_config(void)")
som = som[:i] + defs + som[i:]
open(som_f, "w").write(som)
for w in writes:
    print("psu_init PL width: %-28s mask %s = %s" % (w[0].replace("_OFFSET", ""), w[1], w[2]))
EOF
    fi
    # Carrier USB0 clocks (2026-12-18): the SOM psu_init leaves USB0_BUS_REF and USB3_DUAL_REF at their reset values
    # (clock off, 83 MHz / 6.25 MHz). AMD's Kria U-Boot gets them set by its own "usb start" (preboot, dwc3 driver,
    # assigned-clock-rates through the PMU); our preboot has no "usb start" (boot time, see below) and Linux's
    # assigned-clock-rates do not take: a full/low-speed device on the KV260's hub (USB mouse) then hung the xHCI host
    # ("not responding to stop endpoint command", HC died). Set here as the carrier's design does, for the SOM's 1 GHz
    # IOPLL: USB0_BUS_REF 250 MHz (IOPLL / 4), USB3_DUAL_REF 20 MHz (IOPLL / 25 / 2).
    python3 - $B/embeddedsw/lib/sw_apps/zynqmp_fsbl/misc/som/psu_init.c <<'EOF'
import re, sys
f = sys.argv[1]
s = open(f).read()
if "KV260 carrier USB0 clocks" in s:
    sys.exit(0)                                     # already added (FSBL tree reused)
if "PSU_Mask_Write(CRL_APB_USB3_DUAL_REF_CTRL_OFFSET" in s or "PSU_Mask_Write(CRL_APB_USB0_BUS_REF_CTRL_OFFSET" in s:
    sys.exit("SOM psu_init already sets the USB0 clocks: check by hand")
if "(0XFF5E0020, 0x00717F00U ,0x00013C00U)" not in s:
    sys.exit("SOM psu_init: IOPLL is not 1 GHz (FBDIV 60, DIV2): USB0 clock divisors to recompute")
m = re.search(r"(unsigned long psu_clock_init_data\(void\)\n\{.*?)(\n\n\treturn 1;\n\})", s, re.S)
if not m:
    sys.exit("SOM psu_init: psu_clock_init_data not found")
add = ("\n\n\t/* KV260 carrier USB0 clocks (a17_5_bootfw.sh bootfw/kv260/board.sh): USB0_BUS_REF 250 MHz, USB3_DUAL_REF"
       " 20 MHz, from IOPLL 1 GHz */\n"
       "\tPSU_Mask_Write(0XFF5E0060U, 0x023F3F07U, 0x02010400U);\n"
       "\tPSU_Mask_Write(0XFF5E004CU, 0x023F3F07U, 0x02021900U);")
s = s[:m.end(1)] + add + s[m.end(1):]
open(f, "w").write(s)
print("psu_init: KV260 USB0 clocks added (USB0_BUS_REF 0x02010400, USB3_DUAL_REF 0x02021900)")
EOF
    [ $? = 0 ] || exit 1
    # PS DDR4-2400 and GPU 600 MHz (2026-12-18, KV260_DDR2400=1 default; 0 keeps AMD's values). The K26 board preset asks
    # for DDR4_2400R at 1200 MHz and GPU 600 MHz, but its CWL 14 is the DDR4-2133 value and Vivado's PLL solver settled
    # on DPLL 1066.7 MHz (DDR4-2133) and GPU 500 MHz from IOPLL; the SOM psu_init has the same. At DPLL 1200 MHz (FBDIV
    # 64 -> 72, as the ZCU104) the GPU takes DPLL/2 = 600 MHz (the preset's request; the ZCU104 runs the same since
    # 2026-12-10). The values below are the register writes that differ between two Vivado 2025.2 psu_init.c of the
    # k26c 1.4 preset: as is, and with DDR 1200 MHz, GPU DPLL/2, TOPSW_MAIN APLL/3 (bootfw/kv260/ddr2400:
    # gen.tcl makes both, wdiff.py prints these rows). The DDR timings are the controller's and PHY's for 1200 MHz
    # (tRFC, tZQ...) with the DDR4-2400T speed bin: CL 17, tRCD/tRP 17, CWL 12, tFAW 30 ns, as AMD answer record 73177
    # gives for this SOM's Micron MT40A512M16LY-062E at 2400 Mb/s (the preset's 2400R CL 16 is under its tAA 13.75 ns;
    # first try 2026-12-18 had CL 16 + CWL 12). The SOM psu_init's DDR writes equal the preset's except DX0/DX1GCR4
    # (board VREF), which stay. Also moved by DPLL 1200:
    # GDMA (DPLL/2) 533 -> 600 MHz, TOPSW_MAIN DPLL/2 533 -> APLL/3 444 MHz (DPLL/2 = 600 is over its 533 limit; the
    # ZCU104 has DPLL/3 = 400), DPLL_TO_LPD /2 -> /3 (400 MHz).
    if [ "${KV260_DDR2400:-1}" = 1 ]; then
    python3 - $B/embeddedsw/lib/sw_apps/zynqmp_fsbl/misc/som/psu_init.c <<'EOF'
import re, sys
f = sys.argv[1]
s = open(f).read()
if "KV260 DDR4-2400" in s:
    sys.exit(0)                                     # already applied (FSBL tree reused)
edits = [
    ("psu_pll_init_data", "CRF_APB_DPLL_CTRL_OFFSET", "0x00717F00U", "0x00014000U", "0x00014800U"),
    ("psu_pll_init_data", "CRF_APB_DPLL_TO_LPD_CTRL_OFFSET", "0x00003F00U", "0x00000200U", "0x00000300U"),
    ("psu_clock_init_data", "CRF_APB_GPU_REF_CTRL_OFFSET", "0x07003F07U", "0x07000100U", "0x07000203U"),
    ("psu_clock_init_data", "CRF_APB_TOPSW_MAIN_CTRL_OFFSET", "0x01003F07U", "0x01000203U", "0x01000300U"),
    ("psu_ddr_init_data", "DDRC_DERATEEN_OFFSET", "0x000003F3U", "0x00000200U", "0x00000300U"),
    ("psu_ddr_init_data", "DDRC_PWRTMG_OFFSET", "0x00FFFF1FU", "0x00408410U", "0x00409410U"),
    ("psu_ddr_init_data", "DDRC_RFSHTMG_OFFSET", "0x0FFF83FFU", "0x008180BBU", "0x009280D2U"),
    ("psu_ddr_init_data", "DDRC_INIT0_OFFSET", "0xC3FF0FFFU", "0x00020106U", "0x00020126U"),
    ("psu_ddr_init_data", "DDRC_INIT2_OFFSET", "0x0000FF0FU", "0x00002305U", "0x00002705U"),
    ("psu_ddr_init_data", "DDRC_INIT3_OFFSET", "0xFFFFFFFFU", "0x07340301U", "0x09640301U"),
    ("psu_ddr_init_data", "DDRC_INIT4_OFFSET", "0xFFFFFFFFU", "0x00200200U", "0x00180200U"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG0_OFFSET", "0x7F3F7F3FU", "0x11102412U", "0x11122814U"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG1_OFFSET", "0x001F1F7FU", "0x0004041AU", "0x0004041DU"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG2_OFFSET", "0x3F3F3F3FU", "0x0708060DU", "0x0609080DU"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG4_OFFSET", "0x1F0F0F1FU", "0x08030409U", "0x0903040AU"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG8_OFFSET", "0x7F7F7F7FU", "0x04040D07U", "0x05050D08U"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG9_OFFSET", "0x40070F3FU", "0x0002030BU", "0x0002040AU"),
    ("psu_ddr_init_data", "DDRC_DRAMTMG11_OFFSET", "0x7F1F031FU", "0x1207010EU", "0x1308010EU"),
    ("psu_ddr_init_data", "DDRC_ZQCTL1_OFFSET", "0x3FFFFFFFU", "0x020196E5U", "0x0201C9C2U"),
    ("psu_ddr_init_data", "DDRC_DFITMG0_OFFSET", "0x1FBFBF3FU", "0x048C820BU", "0x048D8209U"),
    ("psu_ddr_init_data", "DDRC_DFITMG2_OFFSET", "0x00003F3FU", "0x00000A09U", "0x00000B07U"),
    ("psu_ddr_init_data", "DDRC_ODTCFG_OFFSET", "0x0F1F0F7CU", "0x06000604U", "0x06000610U"),
    ("psu_ddr_init_data", "DDR_PHY_PGCR2_OFFSET", "0xFFFFFFFFU", "0x00F10010U", "0x00F12090U"),
    ("psu_ddr_init_data", "DDR_PHY_PTR0_OFFSET", "0xFFFFFFFFU", "0x42C21590U", "0x4B025810U"),
    ("psu_ddr_init_data", "DDR_PHY_PTR1_OFFSET", "0xFFFFFFFFU", "0xD05512C0U", "0xEA601518U"),
    ("psu_ddr_init_data", "DDR_PHY_PLLCR0_OFFSET", "0xFFFFFFFFU", "0x01100000U", "0x000E0000U"),
    ("psu_ddr_init_data", "DDR_PHY_DTPR0_OFFSET", "0xFFFFFFFFU", "0x07241008U", "0x08281109U"),
    ("psu_ddr_init_data", "DDR_PHY_DTPR1_OFFSET", "0xFFFFFFFFU", "0x28200008U", "0x28240008U"),
    ("psu_ddr_init_data", "DDR_PHY_DTPR4_OFFSET", "0xFFFFFFFFU", "0x01762B07U", "0x01A42B08U"),
    ("psu_ddr_init_data", "DDR_PHY_DTPR5_OFFSET", "0xFFFFFFFFU", "0x00331008U", "0x00391109U"),
    ("psu_ddr_init_data", "DDR_PHY_DTPR6_OFFSET", "0xFFFFFFFFU", "0x00000E10U", "0x00000C11U"),
    ("psu_ddr_init_data", "DDR_PHY_MR0_OFFSET", "0xFFFFFFFFU", "0x00000634U", "0x00000864U"),
    ("psu_ddr_init_data", "DDR_PHY_MR2_OFFSET", "0xFFFFFFFFU", "0x00000020U", "0x00000018U"),
    ("psu_ddr_init_data", "DDR_PHY_ZQCR_OFFSET", "0xFFFFFFFFU", "0x008AAA58U", "0x008AEA58U"),
    ("psu_ddr_init_data", "DDR_PHY_DX8SL0PLLCR0_OFFSET", "0xFFFFFFFFU", "0x01100000U", "0x000E0000U"),
    ("psu_ddr_init_data", "DDR_PHY_DX8SL1PLLCR0_OFFSET", "0xFFFFFFFFU", "0x01100000U", "0x000E0000U"),
    ("psu_ddr_init_data", "DDR_PHY_DX8SL2PLLCR0_OFFSET", "0xFFFFFFFFU", "0x01100000U", "0x000E0000U"),
    ("psu_ddr_init_data", "DDR_PHY_DX8SL3PLLCR0_OFFSET", "0xFFFFFFFFU", "0x01100000U", "0x000E0000U"),
    ("psu_ddr_init_data", "DDR_PHY_DX8SL4PLLCR0_OFFSET", "0xFFFFFFFFU", "0x21100000U", "0x200E0000U"),
]
for fn, reg, mask, old, new in edits:
    m = re.search(r"(unsigned long %s\(void\)\s*\{)(.*?)(\n\})" % fn, s, re.S)
    if not m:
        sys.exit("SOM psu_init: %s not found" % fn)
    body, n = re.subn(r"(PSU_Mask_Write\(\s*%s,\s*%s,\s*)%s\)" % (reg, mask, old), r"\g<1>%s)" % new, m.group(2))
    if n != 1:
        sys.exit("SOM psu_init DDR4-2400: %s %s=%s found %d times in %s (SOM psu_init changed?)" % (reg, mask, old, n, fn))
    s = s[:m.start(2)] + body + s[m.end(2):]
s = s.replace("unsigned long psu_ddr_init_data(void)",
              "/* KV260 DDR4-2400 + GPU 600 MHz: register writes changed by a17_5_bootfw.sh (bootfw/kv260/board.sh) */\n"
              "unsigned long psu_ddr_init_data(void)", 1)
open(f, "w").write(s)
print("psu_init: DDR4-2400 (DPLL 1200 MHz), GPU 600 MHz, GDMA 600, TOPSW_MAIN 444 MHz (%d writes)" % len(edits))
EOF
    [ $? = 0 ] || exit 1
    fi
    cd $B/embeddedsw/lib/sw_apps/zynqmp_fsbl/src
    make BOARD=som PROC=a53 A53_STATE=64 "ECFLAGS=-march=armv8-a -DARMA53_64 -Os -flto -ffat-lto-objects -DFSBL_DEBUG"
    cp fsbl.elf $I/fsbl.elf
}

# Kria's environment: its bootcmd becomes kria_bootcmd (the Android boot command falls back to it), its preboot
# without "usb start" (boot time; usb_boot starts USB itself), autoboot delay 1 s as the ZCU104. The production SOM's
# boot menu (bootmenu_0 = default after bootmenu_delay) starts with "SD Boot" instead of "eMMC Boot": the environment
# saved in QSPI is not loaded (bootfw/kv260/uboot_android.config), and with eMMC first an Ubuntu SD card stopped at
# "Couldn't find partition mmc 0:1" on a SOM with an empty eMMC (JTAG test 2026-12-17). eMMC Boot stays in the menu.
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
    # 6.18 got "domain9 request failed for node 22: -13", "set mux failed for pin 52", no USB (KV260 2026-12-17). Run
    # from board_setup (preboot, every boot path) for the KV260 carrier, as Kria's kd240_setup does for the KD240.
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

# PL files for the SD card (see board_config): $DEST/pl/{pl.bin,pl.cmd,pl.scr}, or no $DEST/pl without a PL design.
# pl.cmd runs in the QSPI U-Boot's boot command (source), which has set plp = the FAT partition's number on mmc ${ad}.
# Plain top-level commands and && chains only: hush may expand the ${...} of a whole if block before it runs.
board_pl_files() {
    rm -rf $DEST/pl
    [ -n "$PL" ] || return 0
    local P=$B/pl
    mkdir -p $P $DEST/pl
    cp -f $PL_BIT $P/pl.bit
    echo "all: { [destination_device = pl] $P/pl.bit }" > $P/pl.bif
    bootgen -arch zynqmp -image $P/pl.bif -w on -o $P/pl.bin
    local info=$(bit_info $PL_BIT)
    python3 - $B/xsa/psu_init.c $B/xsa/psu_init.h $PL "${PL#kv260_},$info" "$(basename $PL_BIT)" > $P/pl.cmd <<'EOF'
import re, sys
c, h, pl, amd_pl, bit = open(sys.argv[1]).read(), open(sys.argv[2]).read(), sys.argv[3], sys.argv[4], sys.argv[5]
pat = re.compile(r"PSU_Mask_Write\(\s*((?:FPD|LPD)_SLCR_AFI_FS_OFFSET|AFIFM[0-5]_AFIFM_(?:RD|WR)CTRL_OFFSET),\s*(0x[0-9A-Fa-f]+)U,\s*(0x[0-9A-Fa-f]+)U\);")
writes = pat.findall(c)
if not writes:
    sys.exit("PL XSA psu_init: no AFI width writes")
print("# %s (%s): PL design for Android on the KV260, made by a17_5_bootfw.sh (bootfw/kv260/board.sh)" % (pl, bit))
print("# sourced by the QSPI U-Boot before it boots Android (plp = FAT partition on mmc ad)")
print("echo PL design %s: fpga load pl.bin" % pl)
print("env exists ad || setenv ad 1")   # Android's disk; an older QSPI U-Boot (before 2026-12-24) knows only mmc 1
print("load mmc ${ad}:${plp} 0x10000000 pl.bin && fpga load 0 0x10000000 ${filesize} && setenv amd_pl %s" % amd_pl)
print("# PS-PL interface widths of the design (its psu_init; the Kria SOM boot firmware leaves them at 128 bit)")
for name, mask, val in writes:
    d = re.search(r"^#define\s+%s\s+0[Xx]([0-9A-Fa-f]+)U?L?" % name, h, re.M)
    if not d:
        sys.exit("PL XSA psu_init.h: no #define %s" % name)
    a, m, v = int(d.group(1), 16), int(mask, 16), int(val, 16)
    print("# %s mask 0x%08X = 0x%08X" % (name.replace("_OFFSET", ""), m, v))
    print("setexpr.l plw *0x%08X '&' 0x%08X" % (a, ~m & 0xFFFFFFFF))
    print("setexpr.l plw ${plw} '|' 0x%08X" % (v & m))
    print("mw.l 0x%08X ${plw}" % a)
print("echo PL design %s: amd_pl=${amd_pl}" % pl)
EOF
    mkimage -A arm64 -T script -C none -n "$PL PL design" -d $P/pl.cmd $P/pl.scr
    cp -f $P/pl.bin $P/pl.cmd $P/pl.scr $DEST/pl/
    echo "PL files for the SD card's FAT partition: $DEST/pl (pl.bin $(stat -c %s $P/pl.bin) bytes, pl.scr):"
    sed 's/^/  /' $P/pl.cmd
}

board_done() {
    board_pl_files
    echo "KV260 boot firmware: $DEST/BOOT.BIN (QSPI Image A or B, no bitstream); PL design ${PL:-none}${PL:+: $DEST/pl (SD card)}; next: a17_6_build.sh $TARGET"
}
