# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# KV260 (K26 SOM) PS-only psu_init.c from Vivado's k26c 1.4 board preset, for the DDR4-2400 table in
# bootfw/kv260/board.sh (2026-12-18): a_preset = the preset as is (DDR4-2133: DPLL 1066.7 MHz, GPU 500 MHz from IOPLL),
# b_ddr2400 = DDR 1200 MHz (CWL 12: the preset's 14 is the DDR4-2133 value, Vivado refuses it at 2400), GPU DPLL/2
# = 600 MHz, TOPSW_MAIN APLL/3. Each gets <out>/<name>/psu_init.c and clocks.txt (every PS clock's settings).
#   vivado -mode batch -source gen.tcl -tclargs <out folder>     (Vivado 2025.2; a few minutes, no synthesis)
#   python3 wdiff.py <out>/a_preset/psu_init.c <out>/b_ddr2400/psu_init.c    (the writes that differ)
set root [file normalize [expr {$argc ? [lindex $argv 0] : [pwd]}]]
proc gen {name overrides} {
    global root
    set d $root/$name
    file delete -force $d
    create_project $name $d -part xck26-sfvc784-2LV-c
    set_property board_part xilinx.com:k26c:part0:1.4 [current_project]
    create_bd_design ps
    set ps [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e ps]
    apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1"} $ps
    if {[llength $overrides]} { set_property -dict $overrides $ps }
    # every PS clock: requested, actual, source, divisors; the DDR controller settings
    set f [open $d/clocks.txt w]
    foreach p [lsort [list_property $ps]] {
        if {[regexp {^CONFIG\.PSU__(CRF_APB|CRL_APB)__.*__(FREQMHZ|ACT_FREQMHZ|SRCSEL|DIVISOR0|DIVISOR1|FBDIV|DIV2)$} $p]} {
            puts $f "$p = [get_property $p $ps]"
        }
        if {[regexp {^CONFIG\.PSU__(DDRC__|DDR__INTERFACE|OVERRIDE)} $p]} { puts $f "$p = [get_property $p $ps]" }
    }
    close $f
    # the preset's AXI port clocks (HPM0/1 FPD, HPM0 LPD) from pl_clk0, so the design validates
    set clk0 [get_bd_pins ps/pl_clk0]
    foreach p [get_bd_pins -of_objects $ps -filter {TYPE == clk && DIR == I}] { connect_bd_net $clk0 $p }
    validate_bd_design -force
    save_bd_design
    generate_target all [get_files ps.bd]
    foreach x [glob -nocomplain $d/*.gen/sources_1/bd/ps/ip/*/psu_init*] { file copy -force $x $d/ }
    close_project
}
gen a_preset {}
# (2026-12-18) DDR4-2400T timings, not the preset's 2400R CL16: AMD answer record 73177 (this SOM's Micron
# MT40A512M16LY-062E, a DDR4-3200 part, at 2400 Mb/s): its backward-compatible operating points at 2400 are the -083 /
# -083D speed grades = DDR4-2400T (CL 17) / 2400U (CL 18); tAA and tRCD 13.75 ns = 16.5 tCK at 833 ps, so CL / tRCD /
# tRP 16 are below the part's spec. tFAW: 28 tCK = 23.3 ns for its 2 KB page, under 30 ns -> 30 ns.
# (before: gen b_ddr2400 with CWL 12 alone on top of the preset's 2400R CL 16; a commented-out line may not end in a
# backslash in Tcl, it would continue the comment)
gen b_ddr2400 [list \
    CONFIG.PSU__DDRC__SPEED_BIN {DDR4_2400T} \
    CONFIG.PSU__DDRC__CL {17} \
    CONFIG.PSU__DDRC__T_RCD {17} \
    CONFIG.PSU__DDRC__T_RP {17} \
    CONFIG.PSU__DDRC__T_FAW {30.0} \
    CONFIG.PSU__DDRC__CWL {12} \
    CONFIG.PSU__CRF_APB__DDR_CTRL__FREQMHZ {1200} \
    CONFIG.PSU__CRF_APB__GPU_REF_CTRL__SRCSEL {DPLL} \
    CONFIG.PSU__CRF_APB__GPU_REF_CTRL__FREQMHZ {600} \
    CONFIG.PSU__CRF_APB__TOPSW_MAIN_CTRL__SRCSEL {APLL} \
    CONFIG.PSU__CRF_APB__TOPSW_MAIN_CTRL__FREQMHZ {533.333} \
    CONFIG.PSU__CRF_APB__ACPU_CTRL__FREQMHZ {1333.333} ]
