# Copyright (C) 2026 Dmitriy Ivashin
# SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
#
# adb over a serial port, the side on the PC (Windows, PowerShell 5.1 or 7; nothing to install). The board runs adb_uart.
#   .\adb_uart.ps1 -Port COM4                      leave it running, then in another window:
#   adb connect 127.0.0.1:5560
# -Baud has to be the board's (vendor.adb_uart.rc, 3000000). Ctrl+C ends it.
# -Port tcp:<host>:<port> uses a network connection instead of the serial port, -Loss <percent> damages that share of the
# frames in both directions: both for tests without a board. The frames are described in adb_uart.c.
param([string]$Port = 'COM4', [int]$Baud = 3000000, [int]$Listen = 5560, [double]$Loss = 0, [int]$Seconds = 0)

$src = @'
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Threading;

public class AdbUart {
    const int DATA = 1, SYN = 2, FIN = 4, NAK = 8, PING = 16, HDR = 8, MAX = 512, WINDOW = 16;
    readonly object l = new object();
    readonly Stream io;
    readonly int baud;
    readonly double loss;
    readonly Random rnd = new Random();
    readonly Queue<byte[]> toLine = new Queue<byte[]>(), toAdb = new Queue<byte[]>();
    readonly byte[][] win = new byte[WINDOW][];
    static readonly uint[] table = new uint[256];
    TcpClient adb;
    byte session, txBase, txNext, rxNext;
    bool open, naked;
    long sentAt, nakAt, heardAt, askedAt, bytesIn, bytesOut, resent, bad;
    byte[] rx = new byte[65536];
    int rxLen;

    static AdbUart() {
        for (uint i = 0; i < 256; i++) { uint c = i; for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xedb88320 ^ (c >> 1) : c >> 1; table[i] = c; }
    }
    public AdbUart(Stream s, int b, double lossPercent) { io = s; baud = b; loss = lossPercent / 100; session = (byte) rnd.Next(1, 255); }

    static uint Crc(byte[] b, int o, int n) { uint c = 0xffffffff; for (int i = 0; i < n; i++) c = table[(c ^ b[o + i]) & 0xff] ^ (c >> 8); return ~c; }
    static long Now() { return Stopwatch.GetTimestamp() * 1000 / Stopwatch.Frequency; }
    long Rto() { return 2L * WINDOW * (HDR + MAX + 4) * 10 * 1000 / baud + 100; }
    static void Say(string s) { Console.WriteLine(DateTime.Now.ToString("HH:mm:ss ") + s); }

    void Frame(int flags, int seq, byte[] d) {
        int n = d == null ? 0 : d.Length;
        byte[] f = new byte[HDR + n + 4];
        f[0] = 0xa5; f[1] = 0x5a; f[2] = (byte) flags; f[3] = session; f[4] = (byte) seq; f[5] = rxNext; f[6] = (byte) n; f[7] = (byte) (n >> 8);
        if (n > 0) Buffer.BlockCopy(d, 0, f, HDR, n);
        uint c = Crc(f, 2, HDR - 2 + n);
        for (int i = 0; i < 4; i++) f[HDR + n + i] = (byte) (c >> (8 * i));
        if (loss > 0 && rnd.NextDouble() < loss) f[rnd.Next(f.Length)] ^= 0x10;
        toLine.Enqueue(f);
        Monitor.PulseAll(l);
    }

    void Close(string why, bool tell) {
        if (adb == null) return;
        Say("connection closed: " + why + "; " + bytesOut / 1024 + " KB to the board, " + bytesIn / 1024 + " KB from it, "
            + resent + " frames sent again, " + bad + " damaged");
        if (tell) for (int i = 0; i < 3; i++) Frame(FIN, 0, null);
        TcpClient a = adb; adb = null; open = false;
        byte[][] rest = toAdb.ToArray(); toAdb.Clear();     // the board's last words, e.g. the answer to "adb root"
        ThreadPool.QueueUserWorkItem(delegate {
            try { Thread.Sleep(20); foreach (byte[] d in rest) a.GetStream().Write(d, 0, d.Length); } catch (Exception) { }
            try { a.Close(); } catch (Exception) { }
        });
        Monitor.PulseAll(l);
    }

    void Resend() {
        for (byte i = txBase; i != txNext; i++) { Frame(DATA, i, win[i % WINDOW]); resent++; }
        sentAt = Now();
    }

    void Received(byte[] b, int o, int n) {
        int flags = b[o + 2]; byte seq = b[o + 4], ack = b[o + 5];
        if (adb == null || b[o + 3] != session) return;
        heardAt = Now();
        if ((flags & FIN) != 0) { Close(open ? "by the board" : "adbd on the board does not answer", false); return; }
        if ((flags & SYN) != 0) { if (!open) { open = true; Say("board answered"); Monitor.PulseAll(l); } return; }
        if (!open) return;
        if (ack != txBase && (byte) (ack - txBase) <= (byte) (txNext - txBase)) { txBase = ack; sentAt = Now(); Monitor.PulseAll(l); }
        if ((flags & NAK) != 0 && txBase != txNext && toLine.Count == 0) Resend();
        if ((flags & DATA) == 0) return;
        if (seq == rxNext && toAdb.Count < 4096) {
            byte[] d = new byte[n]; Buffer.BlockCopy(b, o + HDR, d, 0, n);
            toAdb.Enqueue(d); bytesIn += n; rxNext++; naked = false;
            Frame(0, 0, null);
        } else if (seq != rxNext && (byte) (rxNext - seq) <= WINDOW) {
            Frame(0, 0, null);
        } else if (!naked || Now() - nakAt > Rto()) {
            Frame(NAK, 0, null); naked = true; nakAt = Now();
        }
    }

    void Reader() {
        byte[] t = new byte[4096];
        for (;;) {
            int n;
            try { n = io.Read(t, 0, t.Length); } catch (TimeoutException) { continue; }
            if (n <= 0) throw new IOException("serial port gone");
            lock (l) {
                if (rxLen + n > rx.Length) rxLen = 0;
                Buffer.BlockCopy(t, 0, rx, rxLen, n); rxLen += n;
                int i = 0;
                while (rxLen - i >= HDR + 4) {
                    int d = rx[i + 6] | rx[i + 7] << 8;
                    if (rx[i] != 0xa5 || rx[i + 1] != 0x5a || d > MAX) { i++; continue; }
                    if (rxLen - i < HDR + d + 4) break;
                    uint c = BitConverter.ToUInt32(rx, i + HDR + d);
                    if (c != Crc(rx, i + 2, HDR - 2 + d) || (loss > 0 && rnd.NextDouble() < loss)) { bad++; i++; continue; }
                    Received(rx, i, d);
                    i += HDR + d + 4;
                }
                rxLen -= i; Buffer.BlockCopy(rx, i, rx, 0, rxLen);
            }
        }
    }

    void Writer() {
        List<byte> all = new List<byte>();
        for (;;) {
            lock (l) { while (toLine.Count == 0) Monitor.Wait(l); all.Clear(); while (toLine.Count > 0 && all.Count < 2048) all.AddRange(toLine.Dequeue()); }
            byte[] b = all.ToArray(); io.Write(b, 0, b.Length); io.Flush();
        }
    }

    void ToAdb() {
        for (;;) {
            byte[] d; TcpClient a;
            lock (l) { while (toAdb.Count == 0 || adb == null) Monitor.Wait(l); d = toAdb.Dequeue(); a = adb; }
            try { a.GetStream().Write(d, 0, d.Length); } catch (Exception) { lock (l) if (a == adb) Close("by adb", true); }
        }
    }

    void Timer() {
        for (;;) {
            Thread.Sleep(20);
            lock (l) {
                if (adb == null) continue;
                long t = Now();
                if (!open) { if (t - askedAt > 300) { askedAt = t; Frame(SYN, 0, null); } }
                else if (txBase != txNext && toLine.Count == 0 && t - sentAt > Rto()) Resend();
                else if (t - heardAt > 1500 && t - askedAt > 500) { askedAt = t; Frame(PING, 0, null); }
                if (t - heardAt > 6000) Close(open ? "the board is silent" : "no answer from the board (adb_uart running? same baud rate?)", true);
            }
        }
    }

    void FromAdb(TcpClient a) {
        byte[] t = new byte[MAX];
        try {
            for (;;) {
                lock (l) { while (a == adb && (!open || (byte) (txNext - txBase) >= WINDOW)) Monitor.Wait(l); if (a != adb) return; }
                int n = a.GetStream().Read(t, 0, MAX);
                lock (l) {
                    if (a != adb) return;
                    if (n <= 0) { Close("by adb", true); return; }
                    byte[] d = new byte[n]; Buffer.BlockCopy(t, 0, d, 0, n);
                    win[txNext % WINDOW] = d; if (txNext == txBase) sentAt = Now();
                    Frame(DATA, txNext, d); txNext++; bytesOut += n;
                }
            }
        } catch (Exception) { lock (l) if (a == adb) Close("by adb", true); }
    }

    void Start(ThreadStart s) {
        Thread t = new Thread(delegate() { try { s(); } catch (Exception e) { Say("ERROR: " + e.Message); Environment.Exit(1); } });
        t.IsBackground = true; t.Start();
    }

    public void Run(int port, int seconds) {
        Start(Reader); Start(Writer); Start(ToAdb); Start(Timer);
        TcpListener s = new TcpListener(IPAddress.Loopback, port); s.Start();
        Say("ready: adb connect 127.0.0.1:" + port);
        long end = seconds > 0 ? Now() + seconds * 1000L : long.MaxValue;
        while (Now() < end) {                       // polled: Ctrl+C has to get through
            if (!s.Pending()) { Thread.Sleep(50); continue; }
            TcpClient a = s.AcceptTcpClient(); a.NoDelay = true;
            lock (l) {
                if (adb != null) { a.Close(); continue; }       // adb's own reconnect was faster: that one stays
                session = (byte) (session % 255 + 1); txBase = txNext = rxNext = 0; naked = false;
                bytesIn = bytesOut = resent = bad = 0; heardAt = Now(); askedAt = 0; adb = a;
                Say("adb connected, asking the board");
            }
            new Thread(delegate() { FromAdb(a); }) { IsBackground = true }.Start();
        }
        lock (l) Close("end", true);
        Thread.Sleep(200); s.Stop();
    }
}
'@
if (-not ('AdbUart' -as [type])) {
    if ($PSVersionTable.PSVersion.Major -ge 6) { Add-Type -TypeDefinition $src } else { Add-Type -TypeDefinition $src -ReferencedAssemblies System }
}
if ($Port -match '^tcp:(.+):(\d+)$') {
    $dev = New-Object Net.Sockets.TcpClient $Matches[1], ([int]$Matches[2]); $dev.NoDelay = $true
    $io = $dev.GetStream()
} else {
    $dev = New-Object IO.Ports.SerialPort $Port, $Baud, 'None', 8, 'One'
    $dev.ReadBufferSize = 1MB; $dev.WriteBufferSize = 64KB; $dev.Handshake = 'None'; $dev.DtrEnable = $false; $dev.RtsEnable = $false
    try { $dev.Open() } catch { Write-Host "$Port cannot be opened: $($_.Exception.InnerException.Message) Ports: $([IO.Ports.SerialPort]::GetPortNames() -join ', ')"; exit 1 }
    $dev.DiscardInBuffer(); $io = $dev.BaseStream
}
Write-Host "$Port, $Baud baud"
$relay = New-Object AdbUart $io, $Baud, $Loss
try { $relay.Run($Listen, $Seconds) } finally { $dev.Close() }
