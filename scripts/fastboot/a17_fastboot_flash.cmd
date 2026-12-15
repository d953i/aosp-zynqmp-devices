@echo off
rem Copyright (C) 2026 Dmitriy Ivashin
rem SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
rem Flash an AOSP 17 ZCU104 build to the board's SD card over USB with fastboot (Windows), without taking the card out.
rem Same steps as a17_fastboot_flash.sh (boot images to both slots, super, BOOT.BIN, misc erased -> slot a).
rem
rem Board: a card that already boots U-Boot, a USB cable from this PC to the ZCU104 USB 3.0 port (PS USB0, not the
rem   JTAG/UART one), U-Boot in fastboot mode: "adb reboot bootloader" from Android, or "fastboot usb 0" at the
rem   U-Boot prompt (serial console 115200 8N1).
rem PC: fastboot.exe from Android platform-tools in PATH or next to this file. The board shows up as USB 18D1:4EE0
rem   ("Android Bootloader Interface"); if Device Manager shows no driver, install Google's USB driver
rem   (https://developer.android.com/studio/run/win-usb) and pick "Android Bootloader Interface".
rem
rem Or over Ethernet, no USB cable or driver: -u <board ip>; the board's U-Boot in network fastboot: "adb reboot
rem   bootloader" (or "su 0 reboot bootloader" on the serial console: U-Boot takes a DHCP address and prints
rem   "fastboot -s udp:<ip>"), or "scsi scan; setenv autoload no; dhcp; fastboot udp" at the U-Boot prompt (scsi scan
rem   finds the SSD; without it fastboot answers "no such device").
rem
rem Android lives on the SD card or on the ZCU104's M.2 SATA SSD (since 2026-12-10, both kept): U-Boot boots the disk
rem named in android.env on the SD card's FAT partition (android_media=sd|ssd; no file/empty = auto: the SSD if it has
rem the Android partitions, else the SD card) and fastboot flashes that disk by GPT name. BOOT.BIN stays on the SD
rem card. The ZCU104/KV260 USB ports are host only: use -u (fastboot over Ethernet).
rem
rem Usage: a17_fastboot_flash.cmd [-m sd^|ssd^|auto] [-S] [-g] [-w] [-n] [-u <board ip>]   (images next to it)
rem   -m  where Android lives (written to android.env, the board boots from there from now on); without -m: the
rem       disk U-Boot chose at this boot
rem   -S  only select the disk (-m) and reboot, no images
rem   -g  first create the Android partition table on the SSD (ERASES THE WHOLE SSD); implies -w and -m ssd
rem   -w  also wipe userdata and metadata (factory reset)
rem   -n  do not write BOOT.BIN
rem   -k  kernel only: boot, vendor_boot and BOOT.BIN, no super.img (~1 min instead of ~20); only when the Android
rem       partitions in super are unchanged since the last full flash
rem   -u  fastboot over Ethernet (UDP) instead of USB
rem Examples: -u <ip> -m ssd -g (new SSD), -u <ip> -m sd (SD card), -u <ip> -m sd -S (switch to the SD card only)
setlocal
set D=%~dp0
set WIPE=0
set BOOTFW=1
set NET=
set GPT=0
set MEDIA=
set SELECT=0
set KONLY=0
:args
if "%~1"=="-k" (set KONLY=1& shift & goto args)
if "%~1"=="-g" (set GPT=1& set WIPE=1& shift & goto args)
if "%~1"=="-w" (set WIPE=1& shift & goto args)
if "%~1"=="-n" (set BOOTFW=0& shift & goto args)
if "%~1"=="-u" (set NET=%~2& shift & shift & goto args)
if "%~1"=="-m" (set MEDIA=%~2& shift & shift & goto args)
if "%~1"=="-S" (set SELECT=1& shift & goto args)
if not "%~1"=="" (echo unknown option %1& goto fail)
if defined MEDIA if not "%MEDIA%"=="sd" if not "%MEDIA%"=="ssd" if not "%MEDIA%"=="auto" (echo -m: sd, ssd or auto& goto fail)
if %GPT%==1 if "%MEDIA%"=="sd" (echo -g creates the SSD's partition table: use -m ssd& goto fail)
if %GPT%==1 if "%MEDIA%"=="auto" (echo -g creates the SSD's partition table: use -m ssd& goto fail)
if %GPT%==1 set MEDIA=ssd
if %SELECT%==1 if not defined MEDIA (echo -S needs -m sd, ssd or auto& goto fail)
if %KONLY%==1 if %WIPE%==1 (echo -k cannot be combined with -g/-w: they need the full images& goto fail)

set FB=fastboot
if exist "%D%fastboot.exe" set FB="%D%fastboot.exe"
%FB% --version >nul 2>&1 || (echo fastboot.exe not found: put Android platform-tools in PATH& goto fail)
if defined NET set FB=%FB% -s udp:%NET%
rem if %SELECT%==0 for %%f in (boot.img vendor_boot.img super.img) do if not exist "%D%%%f" (echo missing %D%%%f& goto fail)
if %SELECT%==0 for %%f in (boot.img vendor_boot.img) do if not exist "%D%%%f" (echo missing %D%%%f& goto fail)
if %SELECT%==0 if %KONLY%==0 if not exist "%D%super.img" (echo missing %D%super.img, or use -k& goto fail)
if %SELECT%==0 if %BOOTFW%==1 if not exist "%D%BOOT.BIN" (echo missing %D%BOOT.BIN, or use -n& goto fail)
if exist "%D%BUILD_INFO" type "%D%BUILD_INFO"

if defined NET goto waitnet
echo Waiting for the board in fastboot mode (adb reboot bootloader, or "fastboot usb 0" in U-Boot)...
:wait
%FB% devices 2>nul | findstr /c:"fastboot" >nul || (timeout /t 1 /nobreak >nul & goto wait)
%FB% devices
goto found
:waitnet
rem network devices are not listed by "fastboot devices": ask the board itself
echo Waiting for the board's U-Boot fastboot at udp:%NET% (adb reboot bootloader, or "dhcp; fastboot udp" in U-Boot)...
:waitnet2
%FB% getvar product >nul 2>&1 || (timeout /t 2 /nobreak >nul & goto waitnet2)
%FB% getvar product
:found
set IF=the disk U-Boot chose
if not defined MEDIA goto media_done
rem the choice for all later boots: android.env on the SD card's FAT partition (the boot command imports it)
if "%MEDIA%"=="auto" (set ENVLINE=android_media=) else (set ENVLINE=android_media=%MEDIA%)
powershell -NoProfile -Command "[IO.File]::WriteAllText('%TEMP%\a17_android.env', '%ENVLINE%' + [char]10)" || goto fail
%FB% stage "%TEMP%\a17_android.env" || goto fail
%FB% oem "run:fatwrite mmc 0:1 0x10000000 android.env ${filesize}" || goto fail
del "%TEMP%\a17_android.env"
rem this fastboot session flashes the chosen disk (auto as at boot: the SSD if it has a misc partition)
if "%MEDIA%"=="sd" set IF=mmc
if "%MEDIA%"=="ssd" set IF=scsi
if "%MEDIA%"=="auto" set IF=mmc
if "%MEDIA%"=="auto" %FB% oem "run:part number scsi 0 misc bpn" >nul 2>&1 && set IF=scsi
%FB% oem "run:setenv fastboot_blk_iface %IF%" || goto fail
%FB% oem "run:setenv fastboot_blk_dev 0" || goto fail
echo Android media: %MEDIA% = %IF% 0
if %SELECT%==1 (
    %FB% reboot
    echo Selected %MEDIA%; the board boots Android from %IF% 0.
    goto end
)
:media_done
if %GPT%==1 (
    rem Android partition table on the SSD (scsi 0), the SD layout's names and sizes without the FAT boot partition
    echo Creating the Android partition table on the SSD, everything on it is erased...
    rem Off 2026-12-10: a fastboot command is at most 64 bytes, U-Boot got the list cut off (Partition list incomplete)
    rem %FB% oem "run:gpt write scsi 0 \"name=misc,start=1M,size=1M;name=boot_a,size=64M;name=boot_b,size=64M;name=vendor_boot_a,size=32M;name=vendor_boot_b,size=32M;name=metadata,size=16M;name=super,size=8G;name=userdata,size=-\"" || goto fail
    rem the list is assembled in U-Boot variable p, one partition per command, each command under 64 bytes
    %FB% oem "run:setenv p" || goto fail
    for %%e in ("name=misc,start=1M,size=1M" "name=boot_a,size=64M" "name=boot_b,size=64M" "name=vendor_boot_a,size=32M" "name=vendor_boot_b,size=32M" "name=metadata,size=16M" "name=super,size=8G" "name=userdata,size=-") do (
        %FB% oem "run:setenv p \"${p}%%~e;\"" || goto fail
    )
    %FB% oem "run:gpt write %IF% 0 \"$p\"" || goto fail
    rem U-Boot keeps the partition table type found at its SSD scan: restart it, it comes back to fastboot by itself
    echo Restarting U-Boot to read the new partition table...
    %FB% reboot
    timeout /t 15 /nobreak >nul
    call :waitgpt
)
rem for %%p in (boot_a boot_b vendor_boot_a vendor_boot_b super misc) do (
rem     %FB% getvar partition-size:%%p 2>&1 | findstr /c:"partition-size:%%p: 0x" >nul || (echo no partition %%p on the card: write the SD image first& goto fail)
rem )
rem for %%p in (boot_a boot_b vendor_boot_a vendor_boot_b super misc metadata userdata) do (
rem     %FB% getvar partition-size:%%p 2>&1 | findstr /c:"partition-size:%%p: 0x" >nul || (echo no partition %%p on the SSD: create the partition table first with -g, erases the SSD& goto fail)
rem )
for %%p in (boot_a boot_b vendor_boot_a vendor_boot_b super misc metadata userdata) do (
    %FB% getvar partition-size:%%p 2>&1 | findstr /c:"partition-size:%%p: 0x" >nul || (echo no partition %%p on %IF%: SSD - use -m ssd -g, erases the SSD; SD card - write the SD image& goto fail)
)

rem both slots the same: super.img holds slot a's and slot b's logical partitions, so U-Boot can fall back to b
%FB% flash boot_a "%D%boot.img" || goto fail
%FB% flash boot_b "%D%boot.img" || goto fail
%FB% flash vendor_boot_a "%D%vendor_boot.img" || goto fail
%FB% flash vendor_boot_b "%D%vendor_boot.img" || goto fail
rem %FB% flash super "%D%super.img" || goto fail
if %KONLY%==1 (echo kernel only, -k: super left as it is) else (%FB% flash super "%D%super.img" || goto fail)
if %BOOTFW%==1 (
    %FB% stage "%D%BOOT.BIN" || goto fail
    %FB% oem "run:fatwrite mmc 0:1 0x10000000 BOOT.BIN ${filesize}" || goto fail
)
rem Off 2026-12-10: U-Boot's block backend cannot erase on the SSD (failed to erase partition): zeros instead
rem %FB% erase misc || goto fail
powershell -NoProfile -Command "[IO.File]::WriteAllBytes('%TEMP%\a17_zero1m.img', (New-Object byte[] 1048576))" || goto fail
%FB% flash misc "%TEMP%\a17_zero1m.img" || goto fail
del "%TEMP%\a17_zero1m.img"
rem zeros over the start only: U-Boot "erases" the SSD by writing zeros, ~110 GB of userdata would take hours
rem if %WIPE%==1 (
rem     %FB% erase metadata || goto fail
rem     %FB% erase userdata || goto fail
rem )
if %WIPE%==1 (
    powershell -NoProfile -Command "[IO.File]::WriteAllBytes('%TEMP%\a17_zero16m.img', (New-Object byte[] 16777216))" || goto fail
    %FB% flash metadata "%TEMP%\a17_zero16m.img" || goto fail
    %FB% flash userdata "%TEMP%\a17_zero16m.img" || goto fail
    del "%TEMP%\a17_zero16m.img"
)
%FB% reboot
echo Flashed to %IF%; the board boots Android slot a.
goto end
:fail
echo FAILED
:end
pause
goto :eof

:waitgpt
%FB% getvar product >nul 2>&1 && goto :eof
timeout /t 2 /nobreak >nul
goto waitgpt
