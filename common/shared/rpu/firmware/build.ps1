# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Build the ZCU104 RPU service firmware (R5 core 0, bare metal, OpenAMP rpmsg) against the Vitis 2025.2
# standalone BSP made by vitis_platform.py. Writes zcu104_rpu0.elf (debug info stripped) next to this script for
# the prebuilt_firmware module in ../Android.bp; out/ keeps the objects, the map and the unstripped ELF.
#   pwsh -File build.ps1 -Bsp <workspace>\zcu104_r5_plat\psu_cortexr5_0\standalone_r5_0\bsp [-Board zcu104|kv260]
# -Board kv260 (2026-12-18): kv260_rpu0.elf, the same firmware without UART output (RPU_NO_UART, helper.c: the BSP's
# stdout is PS UART0, off on the KV260). Same BSP: the RPU, GIC, IPI and TCM are the same in the K26.
param(
    [Parameter(Mandatory)] [string]$Bsp,
    [ValidateSet('zcu104', 'kv260')] [string]$Board = 'zcu104',
    [string]$Tools = 'C:\AMDDesignTools\2025.2\Vitis\gnu\armr5\nt\gcc-arm-none-eabi\bin'
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$src = Join-Path $here 'src'
#$out = Join-Path $here 'out'
# (2026-12-18: one out folder per board; zcu104 keeps out/)
$out = Join-Path $here $(if ($Board -eq 'zcu104') { 'out' } else { "out_$Board" })
$name = "${Board}_rpu0"
$gcc = Join-Path $Tools 'armr5-none-eabi-gcc.exe'
New-Item -ItemType Directory -Force $out | Out-Null

$cflags = @('-DSDT', '-mcpu=cortex-r5', '-mfloat-abi=hard', '-mfpu=vfpv3-d16', '-DARMR5',
    '-DXLNX_PLATFORM', '-D__BAREMETAL__', '-O2', '-g', '-Wall', '-Wextra', '-fno-tree-loop-distribute-patterns',
    # the template's pre-SDT names for the BSP's SDT ones (GIC lookup by base address, RPU0 IPI = channel 1)
    '-DXPAR_SCUGIC_0_DEVICE_ID=XPAR_XSCUGIC_0_BASEADDR',
    '-DXPAR_XIPIPSU_0_INT_ID=XPAR_XIPIPSU_0_INTR',
    '-DXPAR_XIPIPSU_0_BASE_ADDRESS=XPAR_XIPIPSU_0_BASEADDR',
    "-I$src", "-I$Bsp\include",
    # source names (__FILE__) without this machine's paths; the BSP's libraries: vitis_platform.py
    "-ffile-prefix-map=$Bsp=bsp", "-ffile-prefix-map=$here\=")
#if ($Board -eq 'kv260') { $cflags += '-DRPU_NO_UART' }
# 2026-12-18: + RPU_BOARD_KV260 (the "info" reply names the board)
if ($Board -eq 'kv260') { $cflags += '-DRPU_NO_UART', '-DRPU_BOARD_KV260' }

$objs = @()
foreach ($c in 'rpu_service.c', 'platform_info.c', 'rsc_table.c', 'zynqmp_r5_a53_rproc.c', 'helper.c') {
    $o = Join-Path $out ($c -replace '\.c$', '.o')
    & $gcc @cflags -c (Join-Path $src $c) -o $o
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $c" }
    $objs += $o
}
#$elf = Join-Path $out 'zcu104_rpu0.elf'
$elf = Join-Path $out "$name.elf"
$lflags = @('-mcpu=cortex-r5', '-mfloat-abi=hard', '-mfpu=vfpv3-d16',
    ('-Wl,-T,' + (Join-Path $src 'lscript.ld')), "-L$Bsp\lib", '-Wl,--start-group') + $objs +
    @('-lxil', '-lxilstandalone', '-lxiltimer', '-lmetal', '-lopen_amp', '-lgcc', '-lc', '-Wl,--end-group',
      ('-Wl,-Map,' + (Join-Path $out "$name.map")), '-o', $elf)
if ($Board -eq 'kv260') { $lflags += '-Wl,--wrap=outbyte' }
& $gcc @lflags
if ($LASTEXITCODE -ne 0) { throw 'link failed' }
& (Join-Path $Tools 'armr5-none-eabi-size.exe') $elf
& (Join-Path $Tools 'armr5-none-eabi-strip.exe') --strip-debug -o (Join-Path $here "$name.elf") $elf
if ($LASTEXITCODE -ne 0) { throw 'strip failed' }
Get-Item (Join-Path $here "$name.elf") | ForEach-Object { '{0}: {1} bytes' -f $_.FullName, $_.Length }
