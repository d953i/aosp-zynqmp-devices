# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Update an AOSP 17 SD card that already has the A16 layout (written once with write_sd_windows.cmd): writes only
# the partitions asked for from the images next to this script (out_amd_<target>/deploy from a17_7_sd_images.sh),
# instead of the whole 12 GB image. Linux: a17_sd_update.sh does the same.
# Easiest: double-click update_sd_windows.cmd (asks for Administrator rights, the card, and whether to erase user data).
# Or, in an Administrator PowerShell (Windows PowerShell 5.1 or PowerShell 7):
#   .\a17_sd_update.ps1 [-Disk <n>] [-Parts boot,vendor_boot,super,bootbin|all] [-Wipe] [-Yes] [-NoVerify]
# Parts (default boot,vendor_boot,super):
#   boot         boot.img        -> boot_a + boot_b                (kernel + generic ramdisk)
#   vendor_boot  vendor_boot.img -> vendor_boot_a + vendor_boot_b  (device tree + first stage fstab)
#   super        super.img       -> super   (system, vendor, system_ext, product, slots a and b; sparse image)
# Both slots get the same images: U-Boot boots a and falls back to b.
#   bootbin      BOOT.BIN        -> FAT partition "boot" (FSBL, PMU firmware, ATF, U-Boot)
# misc is always zeroed: U-Boot then boots slot a again and a pending "boot recovery" request is gone.
# -Wipe also erases user data (zeroes metadata and the start of userdata; Android formats both on the next boot).
# The card is found by its GPT partition names; any other card is refused (write it with write_sd_windows.cmd first).
# -ToFile <path>: update a card image file instead of a card (testing; bootbin is skipped there).
param([int]$Disk = -1, [string]$Parts = '', [switch]$Wipe, [switch]$Yes, [switch]$NoVerify, [string]$ToFile = '')
$ErrorActionPreference = 'Stop'

function Fail([string]$msg) { Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }

$files = @{ boot = 'boot.img'; vendor_boot = 'vendor_boot.img'; super = 'super.img'; bootbin = 'BOOT.BIN' }
$sel = @($Parts -split '[,\s]+' | Where-Object { $_ })
if ($sel.Count -eq 0) { $sel = @('boot', 'vendor_boot', 'super') }
if ($sel -contains 'all') { $sel = @('boot', 'vendor_boot', 'super', 'bootbin') }
foreach ($p in $sel) { if (-not $files.ContainsKey($p)) { Fail "unknown part '$p' (boot, vendor_boot, super, bootbin, all)" } }
if ($ToFile -and $sel -contains 'bootbin') { 'bootbin skipped: -ToFile'; $sel = @($sel | Where-Object { $_ -ne 'bootbin' }) }

# images next to this script, checked against SHA256SUMS
$sums = @{}
$sumFile = Join-Path $PSScriptRoot 'SHA256SUMS'
if (Test-Path -LiteralPath $sumFile) {
    foreach ($l in Get-Content -LiteralPath $sumFile) { $a = $l -split '\s+\*?'; if ($a.Count -ge 2) { $sums[$a[1]] = $a[0].ToUpper() } }
}
foreach ($p in $sel) {
    $f = Join-Path $PSScriptRoot $files[$p]
    if (-not (Test-Path -LiteralPath $f)) { Fail "missing $f (from a mapped network drive in an Administrator window? copy the folder to a local disk)" }
    if ($sums.ContainsKey($files[$p]) -and (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash -ne $sums[$files[$p]]) {
        Fail "$($files[$p]) does not match SHA256SUMS (damaged copy?)"
    }
}

if ($ToFile) {
    $target = [IO.Path]::GetFullPath($ToFile)
} else {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not (New-Object Security.Principal.WindowsPrincipal $id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        Fail 'needs Administrator rights: double-click update_sd_windows.cmd, or use an Administrator PowerShell'
    }
    $cands = @(Get-Disk | Where-Object { $_.BusType -in 'SD', 'USB', 'MMC' -and -not $_.IsBoot -and -not $_.IsSystem -and $_.Size -le 512GB })
    if ($Disk -lt 0) {
        if ($cands.Count -eq 0) { Fail 'no SD card found: insert the card (reader: SD, USB or MMC) and run again' }
        ''
        $cands | Format-Table Number, FriendlyName, BusType, @{n = 'Size GB'; e = { '{0:N1}' -f ($_.Size / 1GB) } }, PartitionStyle -AutoSize | Out-Host
        $ans = Read-Host 'Number of the SD card to update (Enter = cancel)'
        if (-not $ans) { 'cancelled'; exit 0 }
        $Disk = [int]$ans
    }
    $d = $cands | Where-Object Number -eq $Disk
    if (-not $d) { Fail "disk $Disk is not one of the SD/USB disks listed above" }
    if ($d.IsOffline) { Fail "disk $Disk is offline: bring it online in Disk Management first" }
    $target = "\\.\PhysicalDrive$Disk"
}

# GPT: the A16 layout, by name
$want = 'boot', 'misc', 'boot_a', 'boot_b', 'vendor_boot_a', 'vendor_boot_b', 'metadata', 'super', 'userdata'
$fs = New-Object IO.FileStream($target, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite, 1)
try {
    $sec = New-Object byte[] 512
    $fs.Position = 512; [void]$fs.Read($sec, 0, 512)
    if ([Text.Encoding]::ASCII.GetString($sec, 0, 8) -ne 'EFI PART') { Fail 'no GPT on this card: not an A16 card, write it with write_sd_windows.cmd first' }
    $elba = [BitConverter]::ToUInt64($sec, 72); $n = [BitConverter]::ToUInt32($sec, 80); $esz = [BitConverter]::ToUInt32($sec, 84)
    $len = [int]([math]::Ceiling($n * $esz / 512) * 512)
    $raw = New-Object byte[] $len
    $fs.Position = [long]$elba * 512; $got = 0
    while ($got -lt $len) { $r = $fs.Read($raw, $got, $len - $got); if ($r -le 0) { break }; $got += $r }
} finally { $fs.Dispose() }
$part = [ordered]@{}
for ($i = 0; $i -lt $n; $i++) {
    $o = $i * $esz
    $used = $false; for ($k = 0; $k -lt 16; $k++) { if ($raw[$o + $k]) { $used = $true; break } }
    if (-not $used) { continue }
    $first = [BitConverter]::ToUInt64($raw, $o + 32); $last = [BitConverter]::ToUInt64($raw, $o + 40)
    $name = [Text.Encoding]::Unicode.GetString($raw, $o + 56, 72).TrimEnd([char]0)
    $part[$name] = @{ Start = [long]$first * 512; Size = [long]($last - $first + 1) * 512; Number = $i + 1 }
}
if ((@($part.Keys) -join ',') -ne ($want -join ',')) {
    Fail ("partitions '{0}' are not the A16 layout: write the card with write_sd_windows.cmd first" -f (@($part.Keys) -join ','))
}
if (-not $ToFile) {
    # Windows must not have the Android partitions mounted (it normally ignores them: Linux partition type)
    foreach ($p in Get-Partition -DiskNumber $Disk) {
        if ($p.PartitionNumber -gt 1 -and ($p.DriveLetter -or @($p.AccessPaths | Where-Object { $_ -notlike '\\?\Volume*' }).Count)) {
            Fail "partition $($p.PartitionNumber) of disk $Disk has a drive letter or folder: remove it in Disk Management first"
        }
    }
}

if (-not $Yes -and -not $Wipe) {
    $a = Read-Host 'Also erase user data (apps, settings; Android starts like new)? [y/N]'
    if ($a -in 'y', 'Y', 'yes') { $Wipe = $true }
}
''
"Update {0}:" -f $(if ($ToFile) { $target } else { "disk $Disk, $($d.FriendlyName), {0:N1} GB" -f ($d.Size / 1GB) })
foreach ($p in $sel) {
    switch ($p) { 'bootbin' { "  BOOT.BIN -> FAT partition 'boot'" } 'super' { '  super.img -> super' } default { "  $($files[$p]) -> ${p}_a, ${p}_b" } }
}
'  zero misc (boot slot a)'
if ($Wipe) { '  erase user data (metadata, userdata)' }
if (-not $Yes) {
    $ok = Read-Host 'Type yes to continue'
    if ($ok -ne 'yes') { 'cancelled'; exit 0 }
}

# raw writes; every write is a multiple of 512 bytes at a 512-byte aligned offset (disk handles need that)
$dst = New-Object IO.FileStream($target, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::ReadWrite, 1, [IO.FileOptions]::WriteThrough)
$sha = [Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
$done = New-Object System.Collections.Generic.List[long[]]
$buf = New-Object byte[] (4MB)
function Put([long]$off, [byte[]]$b, [int]$n) {
    $dst.Position = $off; $dst.Write($b, 0, $n); $sha.AppendData($b, 0, $n); $done.Add([long[]]@($off, $n))
}
function Read-Full($f, [byte[]]$b, [int]$n) {
    $got = 0
    while ($got -lt $n) { $r = $f.Read($b, $got, $n - $got); if ($r -le 0) { throw 'image ended early' }; $got += $r }
}
function Put-Zero([string]$name, [long]$n) {
    $p = $part[$name]; $n = [math]::Min($n, $p.Size); [Array]::Clear($buf, 0, $buf.Length); $off = [long]0
    while ($off -lt $n) { $k = [int][math]::Min([long]$buf.Length, $n - $off); Put ($p.Start + $off) $buf $k; $off += $k }
    '  {0,-14} zeroed' -f $name
}
function Put-File([string]$src, [string]$name) {
    $p = $part[$name]; $sw = [Diagnostics.Stopwatch]::StartNew()
    $f = [IO.File]::OpenRead($src)
    try {
        $br = New-Object IO.BinaryReader($f)
        if ($f.Length -ge 28 -and $br.ReadUInt32() -eq [uint32]3978755898) {     # 0xED26FF3A: Android sparse image
            [void]$br.ReadUInt16(); [void]$br.ReadUInt16()
            $fhs = $br.ReadUInt16(); $chs = $br.ReadUInt16(); $bsz = $br.ReadUInt32(); $tblk = $br.ReadUInt32(); $tch = $br.ReadUInt32()
            if ([long]$tblk * $bsz -gt $p.Size) { throw "$src is larger than $name" }
            $f.Position = $fhs; $off = [long]0
            for ($c = 0; $c -lt $tch; $c++) {
                $ctype = $br.ReadUInt16(); [void]$br.ReadUInt16(); $csz = $br.ReadUInt32(); [void]$br.ReadUInt32()
                $f.Position += $chs - 12
                $n = [long]$csz * $bsz
                switch ($ctype) {
                    0xCAC1 {                                                    # raw
                        $o = [long]0
                        while ($o -lt $n) { $k = [int][math]::Min([long]$buf.Length, $n - $o); Read-Full $f $buf $k; Put ($p.Start + $off + $o) $buf $k; $o += $k }
                    }
                    0xCAC2 {                                                    # fill
                        $pat = $br.ReadBytes(4)
                        [Array]::Copy($pat, 0, $buf, 0, 4)
                        for ($j = 4; $j -lt $buf.Length; $j *= 2) { [Array]::Copy($buf, 0, $buf, $j, [math]::Min($j, $buf.Length - $j)) }
                        $o = [long]0
                        while ($o -lt $n) { $k = [int][math]::Min([long]$buf.Length, $n - $o); Put ($p.Start + $off + $o) $buf $k; $o += $k }
                    }
                    0xCAC3 { }                                                  # don't care
                    0xCAC4 { [void]$br.ReadUInt32() }                           # crc32
                    default { throw ('bad sparse chunk type {0:X} in {1}' -f $ctype, $src) }
                }
                $off += $n
            }
        } else {
            if ($f.Length -gt $p.Size) { throw "$src is larger than $name" }
            $f.Position = 0; $off = [long]0
            while ($off -lt $f.Length) {
                $k = [int][math]::Min([long]$buf.Length, $f.Length - $off); Read-Full $f $buf $k
                $w = [int]([math]::Ceiling($k / 512) * 512); if ($w -gt $k) { [Array]::Clear($buf, $k, $w - $k) }
                Put ($p.Start + $off) $buf $w; $off += $w
            }
            [Array]::Clear($buf, 0, $buf.Length)                             # rest of the partition as on a new card
            while ($off -lt $p.Size) { $k = [int][math]::Min([long]$buf.Length, $p.Size - $off); Put ($p.Start + $off) $buf $k; $off += $k }
        }
    } finally { $f.Dispose() }
    '  {0,-14} <- {1} ({2:N0} s)' -f $name, (Split-Path -Leaf $src), $sw.Elapsed.TotalSeconds
}
try {
    foreach ($p in $sel) {
        switch ($p) {
            'boot' { foreach ($s in 'a', 'b') { Put-File (Join-Path $PSScriptRoot 'boot.img') "boot_$s" } }
            'vendor_boot' { foreach ($s in 'a', 'b') { Put-File (Join-Path $PSScriptRoot 'vendor_boot.img') "vendor_boot_$s" } }
            'super' { Put-File (Join-Path $PSScriptRoot 'super.img') 'super' }
        }
    }
    Put-Zero 'misc' $part['misc'].Size
    if ($Wipe) { Put-Zero 'metadata' $part['metadata'].Size; Put-Zero 'userdata' 64MB }
    $dst.Flush()
} catch {
    Fail "writing failed: $($_.Exception.Message)"
} finally { $dst.Dispose() }
$wrote = $sha.GetHashAndReset()

if (-not $NoVerify) {
    $rd = New-Object IO.FileStream($target, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite, 1)
    $total = [long]0
    try {
        foreach ($e in $done) { $rd.Position = $e[0]; Read-Full $rd $buf ([int]$e[1]); $sha.AppendData($buf, 0, [int]$e[1]); $total += $e[1] }
    } finally { $rd.Dispose() }
    if ([BitConverter]::ToString($sha.GetHashAndReset()) -ne [BitConverter]::ToString($wrote)) {
        Fail 'what the card reads back differs from what was written: bad card or reader'
    }
    'checked: the card reads back correctly ({0:N0} MiB)' -f ($total / 1MB)
}

function Move-GptToEnd([string]$path, [long]$bytes) {
    # The image is smaller than the card: move the backup GPT (entries + header) to the card's last sectors and point
    # the primary header at it, as `sgdisk -e`; else the kernel logs "GPT: Use GNU Parted to correct GPT errors" at
    # every boot. Partitions are unchanged (only last_usable_lba grows). Also fixes cards written before.
    $S = 512; $last = [long][math]::Floor($bytes / $S) - 1
    function Set-U64([byte[]]$b, [int]$o, [long]$v) { [Array]::Copy([BitConverter]::GetBytes([uint64]$v), 0, $b, $o, 8) }
    function Set-HeaderCrc([byte[]]$b, [int]$n) {
        [Array]::Clear($b, 16, 4); $c = [long]4294967295
        for ($i = 0; $i -lt $n; $i++) {
            $c = $c -bxor $b[$i]
            for ($k = 0; $k -lt 8; $k++) { if ($c -band 1) { $c = ($c -shr 1) -bxor 3988292384 } else { $c = $c -shr 1 } }
        }
        [Array]::Copy([BitConverter]::GetBytes([uint32]($c -bxor 4294967295)), 0, $b, 16, 4)
    }
    $fs = New-Object IO.FileStream($path, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::ReadWrite, 1, [IO.FileOptions]::WriteThrough)
    try {
        function Read-At([long]$off, [int]$n) {
            $b = New-Object byte[] $n; $fs.Position = $off; $got = 0
            while ($got -lt $n) { $r = $fs.Read($b, $got, $n - $got); if ($r -le 0) { throw 'short read' }; $got += $r }
            return , $b
        }
        function Write-At([long]$off, [byte[]]$b) { $fs.Position = $off; $fs.Write($b, 0, $b.Length) }
        $h = Read-At $S $S
        if ([Text.Encoding]::ASCII.GetString($h, 0, 8) -ne 'EFI PART') { return $false }
        $hsz = [int][BitConverter]::ToUInt32($h, 12); $alt = [long][BitConverter]::ToUInt64($h, 32)
        if ($alt -eq $last) { return $false }
        $elba = [long][BitConverter]::ToUInt64($h, 72); $n = [BitConverter]::ToUInt32($h, 80); $esz = [BitConverter]::ToUInt32($h, 84)
        $es = [long][math]::Ceiling([double]$n * $esz / $S)
        $ents = Read-At ($elba * $S) ([int]($es * $S))
        Set-U64 $h 32 $last; Set-U64 $h 48 ($last - $es - 1); Set-HeaderCrc $h $hsz
        $b = [byte[]]$h.Clone(); Set-U64 $b 24 $last; Set-U64 $b 32 1; Set-U64 $b 72 ($last - $es); Set-HeaderCrc $b $hsz
        Write-At (($last - $es) * $S) $ents
        Write-At ($last * $S) $b
        Write-At $S $h
        if ($alt -lt $last - $es) { Write-At ($alt * $S) (New-Object byte[] $S) }   # old backup header, mid-card
        $m = Read-At 0 $S                                                           # protective MBR covers the card
        if ($m[450] -eq 0xEE) { [Array]::Copy([BitConverter]::GetBytes([uint32][math]::Min($last, 4294967295)), 0, $m, 458, 4); Write-At 0 $m }
        $fs.Flush()
    } finally { $fs.Dispose() }
    return $true
}
$cardBytes = if ($ToFile) { (Get-Item -LiteralPath $target).Length } else { [long]$d.Size }
try { if (Move-GptToEnd $target $cardBytes) { '  backup GPT moved to the end of the card'; if (-not $ToFile) { Update-Disk -Number $Disk } } }
catch { Write-Host "WARNING: could not move the backup GPT to the end of the card: $($_.Exception.Message) (harmless)" -ForegroundColor Yellow }

if ($sel -contains 'bootbin') {
    $p1 = Get-Partition -DiskNumber $Disk -PartitionNumber 1
    if ($p1.Offset -ne $part['boot'].Start) { Fail 'partition 1 is not the GPT boot partition' }
    $added = $false
    if (-not $p1.DriveLetter) { Add-PartitionAccessPath -DiskNumber $Disk -PartitionNumber 1 -AssignDriveLetter; $added = $true; $p1 = Get-Partition -DiskNumber $Disk -PartitionNumber 1 }
    $bb = "$($p1.DriveLetter):\BOOT.BIN"
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'BOOT.BIN') -Destination $bb -Force
    Write-VolumeCache -DriveLetter $p1.DriveLetter
    if ((Get-FileHash -LiteralPath $bb).Hash -ne (Get-FileHash -LiteralPath (Join-Path $PSScriptRoot 'BOOT.BIN')).Hash) { Fail "BOOT.BIN on $($p1.DriveLetter): differs" }
    if ($added) { Remove-PartitionAccessPath -DiskNumber $Disk -PartitionNumber 1 -AccessPath "$($p1.DriveLetter):\" }
    '  {0,-14} <- BOOT.BIN' -f 'boot (FAT)'
}
''
Write-Host 'Done. Eject the card and put it in the board.' -ForegroundColor Green
