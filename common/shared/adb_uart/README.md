# adb over a serial port

For the time without a network: a shell, logs and small files over the board's USB serial cable. ZCU104 only: its second
PS UART is free (interface C of the FT4232, the Windows COM port next to the console's). The KV260 has no second UART on
its cable.

adb speaks USB and TCP only, so two small programs carry the connection over the UART:

- `adb_uart` on the board (service `vendor.adb_uart`, debug builds): `/dev/ttyPS1`, 3000000 baud, to adbd on port 5555
- `pc/adb_uart.ps1` on the PC (Windows, nothing to install)

```powershell
.\adb_uart.ps1 -Port COM4
adb connect 127.0.0.1:5560
```

The UART has no flow control lines. Frames have a number and a CRC-32, and what was lost or damaged is sent again. Measured
on the ZCU104: 270 KB/s in both directions, also with all four cores busy (921600 baud: 75 to 88 KB/s). Too slow for images,
updates and scrcpy.