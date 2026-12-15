# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
# Write the AOSP 17 SD-card image in this folder (*_a17_sd.img.zip from a17_sd_image.sh) to an SD card on Windows.
# Easiest: double-click write_sd_windows.cmd next to this file (asks for Administrator rights, then for the card).
# Or, in an Administrator PowerShell (Windows PowerShell 5.1 or PowerShell 7):
#   .\a17_sd_write.ps1                     list SD/USB disks, ask which one to write
#   .\a17_sd_write.ps1 -Disk <n>           write disk <n> (still asks to confirm unless -Yes)
# Options: -Image <path> (default: the one *_a17_sd.img.zip or *_a17_sd.img next to this script), -NoVerify (skip
#          the read-back check), -Yes (no confirmation), -ToFile <path> (write to a file instead: unzip with checks/test)
# Only SD/USB/MMC disks that are not the boot or system disk and are no larger than 512 GB are offered.
# The first MiB (MBR + GPT) is written last, so Windows sees no partitions while the rest is written.
param([int]$Disk = -1, [string]$Image = "", [switch]$NoVerify, [switch]$Yes, [string]$ToFile = "")
$ErrorActionPreference = 'Stop'

function Fail([string]$msg) { Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }

if (-not $Image) {
    $found = @(Get-ChildItem -Path $PSScriptRoot -File | Where-Object { $_.Name -like '*_a17_sd.img.zip' -or $_.Name -like '*_a17_sd.img' })
    if ($found.Count -eq 0) { Fail "no *_a17_sd.img.zip next to this script ($PSScriptRoot)" }
    if ($found.Count -gt 1) { Fail ("several images here, pick one with -Image: " + (($found | ForEach-Object Name) -join ', ')) }
    $Image = $found[0].FullName
}
if (-not (Test-Path -LiteralPath $Image)) {
    Fail "cannot open $Image (from a mapped network drive in an Administrator window? copy the folder to a local disk)"
}
$Image = (Resolve-Path -LiteralPath $Image).Path

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = $null
if ($Image -like '*.zip') {
    $zip = [IO.Compression.ZipFile]::OpenRead($Image)
    $entry = $zip.Entries | Where-Object { $_.Name -like '*.img' } | Select-Object -First 1
    if (-not $entry) { Fail "no .img inside $Image" }
    $len = $entry.Length
    $shaFile = ($Image -replace '\.zip$', '') + '.sha256'
} else {
    $len = (Get-Item -LiteralPath $Image).Length
    $shaFile = $Image + '.sha256'
}
$expect = $null
if (Test-Path -LiteralPath $shaFile) { $expect = ((Get-Content -LiteralPath $shaFile -Raw) -split '\s+')[0].ToUpper() }
if ($len % 1MB) { Fail 'image size is not a multiple of 1 MiB' }
"Image: {0} ({1:N1} GB)" -f $Image, ($len / 1GB)

if ($ToFile) {
    $target = [IO.Path]::GetFullPath($ToFile)
    [IO.File]::WriteAllBytes($target, [byte[]]@())
} else {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not (New-Object Security.Principal.WindowsPrincipal $id).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        Fail 'needs Administrator rights: double-click write_sd_windows.cmd, or use an Administrator PowerShell'
    }
    $cands = @(Get-Disk | Where-Object { $_.BusType -in 'SD', 'USB', 'MMC' -and -not $_.IsBoot -and -not $_.IsSystem -and $_.Size -le 512GB })
    if ($Disk -lt 0) {
        if ($cands.Count -eq 0) { Fail 'no SD card found: insert the card (reader: SD, USB or MMC) and run again' }
        ''
        $cands | Format-Table Number, FriendlyName, BusType, @{n = 'Size GB'; e = { '{0:N1}' -f ($_.Size / 1GB) } }, PartitionStyle -AutoSize | Out-Host
        $ans = Read-Host 'Number of the SD card to write (Enter = cancel)'
        if (-not $ans) { 'cancelled'; exit 0 }
        $Disk = [int]$ans
    }
    $d = $cands | Where-Object Number -eq $Disk
    if (-not $d) { Fail "disk $Disk is not one of the SD/USB disks listed above" }
    if ($len -gt $d.Size) { Fail ("the image ({0:N1} GB) does not fit this {1:N1} GB card" -f ($len / 1GB), ($d.Size / 1GB)) }
    ''
    "Disk {0}: {1}, {2}, {3:N1} GB" -f $d.Number, $d.FriendlyName, $d.BusType, ($d.Size / 1GB)
    if (-not $Yes) {
        $ok = Read-Host "EVERYTHING on disk $Disk will be erased. Type yes to continue"
        if ($ok -ne 'yes') { 'cancelled'; exit 0 }
    }
    # remove the card's partitions so Windows has no volume mounted on it while we write
    if ($d.PartitionStyle -ne 'RAW') {
        try { Clear-Disk -Number $Disk -RemoveData -RemoveOEM -Confirm:$false }
        catch { "select disk $Disk`nclean`nexit" | diskpart | Out-Null }
    }
    Update-Disk -Number $Disk
    $target = "\\.\PhysicalDrive$Disk"
}

$src = if ($zip) { $entry.Open() } else { [IO.File]::OpenRead($Image) }
$dst = New-Object IO.FileStream($target, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::ReadWrite, 4096, [IO.FileOptions]::WriteThrough)
$sha = [Security.Cryptography.IncrementalHash]::CreateHash([Security.Cryptography.HashAlgorithmName]::SHA256)
$buf = New-Object byte[] (4MB)
$head = New-Object byte[] (1MB)
$pos = [long]0; $sw = [Diagnostics.Stopwatch]::StartNew(); $next = 128MB
try {
    while ($pos -lt $len) {
        $n = 0   # fill the whole buffer (zip streams return short reads)
        while ($n -lt $buf.Length -and $pos + $n -lt $len) {
            $r = $src.Read($buf, $n, [int][math]::Min([long]($buf.Length - $n), $len - $pos - $n))
            if ($r -le 0) { throw 'image ended early' }
            $n += $r
        }
        $sha.AppendData($buf, 0, $n)
        if ($pos -eq 0) {
            [Array]::Copy($buf, 0, $head, 0, 1MB)        # MBR + GPT: written at the end
            $dst.Position = 1MB; $dst.Write($buf, 1MB, $n - 1MB)
        } else {
            $dst.Write($buf, 0, $n)
        }
        $pos += $n
        if ($pos -ge $next) {
            Write-Progress -Activity 'Writing the SD card' -Status ("{0:N0} / {1:N0} MiB, {2:N1} MB/s" -f ($pos / 1MB), ($len / 1MB), ($pos / 1MB / $sw.Elapsed.TotalSeconds)) -PercentComplete ($pos * 100 / $len)
            $next += 128MB
        }
    }
    $dst.Position = 0; $dst.Write($head, 0, $head.Length)
    $dst.Flush()
} catch {
    Fail "writing failed: $($_.Exception.Message)"
} finally {
    $src.Dispose(); $dst.Dispose(); if ($zip) { $zip.Dispose() }
    Write-Progress -Activity 'Writing the SD card' -Completed
}
$got = [BitConverter]::ToString($sha.GetHashAndReset()).Replace('-', '')
"written {0:N0} MiB in {1:N0} s" -f ($len / 1MB), $sw.Elapsed.TotalSeconds
if ($expect -and $got -ne $expect) { Fail "the image's SHA256 differs from $shaFile : the download is damaged, get it again" }

if (-not $NoVerify) {
    $rd = New-Object IO.FileStream($target, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite, 4096)
    $pos = [long]0; $next = 128MB
    try {
        while ($pos -lt $len) {
            $want = [int][math]::Min([long]$buf.Length, $len - $pos); $n = 0
            while ($n -lt $want) { $r = $rd.Read($buf, $n, $want - $n); if ($r -le 0) { throw 'card ended early' }; $n += $r }
            $sha.AppendData($buf, 0, $n); $pos += $n
            if ($pos -ge $next) {
                Write-Progress -Activity 'Checking the SD card' -Status ("{0:N0} / {1:N0} MiB" -f ($pos / 1MB), ($len / 1MB)) -PercentComplete ($pos * 100 / $len)
                $next += 128MB
            }
        }
    } finally { $rd.Dispose(); Write-Progress -Activity 'Checking the SD card' -Completed }
    $back = [BitConverter]::ToString($sha.GetHashAndReset()).Replace('-', '')
    if ($back -ne $got) { Fail 'what the card reads back differs from what was written: bad card or reader' }
    'checked: the card reads back correctly'
}
function Move-GptToEnd([string]$path, [long]$bytes) {
    # The image is smaller than the card: move the backup GPT (entries + header) to the card's last sectors and point
    # the primary header at it, as `sgdisk -e`; else the kernel logs "GPT: Use GNU Parted to correct GPT errors" at
    # every boot. Partitions are unchanged (only last_usable_lba grows).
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
try { if (Move-GptToEnd $target $cardBytes) { '  backup GPT moved to the end of the card' } }
catch { Write-Host "WARNING: could not move the backup GPT to the end of the card: $($_.Exception.Message) (harmless)" -ForegroundColor Yellow }
if (-not $ToFile) { Update-Disk -Number $Disk }
''
Write-Host 'Done. If Windows offers to format the card, click Cancel. Eject the card and put it in the board.' -ForegroundColor Green
