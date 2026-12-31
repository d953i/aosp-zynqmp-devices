/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 *
 * adb_uart: adb over a UART, the side on the board. adbd speaks USB and TCP only: this carries one TCP connection to adbd
 * (127.0.0.1:5555) over the UART, pc/adb_uart.ps1 is the other end. Meant for the time without a network: shell, logs,
 * small files.
 *
 * The UART has no flow control lines, and bytes get lost when the CPU is late. So everything goes in numbered frames with a
 * CRC, and what the other side did not confirm is sent again (go back N):
 *   A5 5A | flags | session | seq | ack | length (2, little endian) | data | CRC-32 (4) over flags..data
 * seq numbers the frames with data, ack is the next number expected. The PC opens a session (SYN, new number for each adb
 * connection), either side ends it (FIN). A frame of a session the board does not know is answered with FIN.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "adb_uart", __VA_ARGS__)
#else
#define LOG(...) do { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } while (0)
#endif

enum { F_DATA = 1, F_SYN = 2, F_FIN = 4, F_NAK = 8, F_PING = 16 };
enum { HDR = 8, MAXDATA = 512, WINDOW = 16, FRAME = HDR + MAXDATA + 4, SOCKBUF = 256 * 1024 };

struct buf { uint8_t *d; size_t len, cap; };

static int tty = -1, sock = -1;
static int baud = 3000000;
static uint8_t session;                                 /* 0: none */
static uint8_t tx_base, tx_next, rx_next;               /* oldest unconfirmed, next to send, next expected */
static struct { uint8_t d[MAXDATA]; uint16_t len; } win[WINDOW];
static int64_t sent_at, nak_at, heard_at;
static int naked;                                       /* asked for rx_next already */
static struct buf to_tty, to_sock, from_tty;
static uint32_t crc_table[256];
static unsigned long resent, bad;

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t) t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffff;
    while (n--) c = crc_table[(c ^ *p++) & 0xff] ^ (c >> 8);
    return ~c;
}

static void put(struct buf *b, const void *p, size_t n) {
    memcpy(b->d + b->len, p, n);                        /* the callers check the room */
    b->len += n;
}

static void drop(struct buf *b, size_t n) {
    b->len -= n;
    memmove(b->d, b->d + n, b->len);
}

static void frame(int flags, int ses, int seq, const uint8_t *p, int n) {
    uint8_t f[FRAME] = {0xa5, 0x5a, flags, ses, seq, rx_next, n & 0xff, n >> 8};
    if (to_tty.len + HDR + n + 4 > to_tty.cap) return;  /* sent again later */
    if (n) memcpy(f + HDR, p, n);
    uint32_t c = crc32(f + 2, HDR - 2 + n);
    for (int i = 0; i < 4; i++) f[HDR + n + i] = c >> (8 * i);
    put(&to_tty, f, HDR + n + 4);
}

/* two windows on the wire and the other side's delays (USB: 16 ms) */
static int rto(void) { return 2 * WINDOW * FRAME * 10 * 1000LL / baud + 100; }

static void close_session(const char *why, int tell) {
    if (!session) return;
    LOG("session %d closed: %s; %lu frames sent again, %lu damaged", session, why, resent, bad);
    if (tell) for (int i = 0; i < 3; i++) frame(F_FIN, session, 0, NULL, 0);
    if (sock >= 0) close(sock);
    sock = -1;
    session = 0;
    to_sock.len = 0;
}

static int connect_adbd(int port) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;
    if (s < 0) return -1;
    if (connect(s, (struct sockaddr *) &a, sizeof(a))) { close(s); return -1; }
    fcntl(s, F_SETFL, O_NONBLOCK);
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return s;
}

static void resend(void) {
    for (uint8_t i = tx_base; i != tx_next; i++, resent++)
        frame(F_DATA, session, i, win[i % WINDOW].d, win[i % WINDOW].len);
    sent_at = now_ms();
}

static void received(const uint8_t *f, int n, int port) {
    int flags = f[2], ses = f[3], seq = f[4], ack = f[5];

    if (flags & F_SYN) {
        if (ses != session) {
            close_session("a new one", 0);
            sock = connect_adbd(port);
            if (sock < 0) { LOG("adbd does not answer on port %d: %s", port, strerror(errno)); frame(F_FIN, ses, 0, NULL, 0); return; }
            session = ses;
            tx_base = tx_next = rx_next = 0;
            naked = 0; resent = bad = 0;
            heard_at = now_ms();
            LOG("session %d", ses);
        }
        frame(F_SYN, ses, 0, NULL, 0);
        return;
    }
    if (ses != session || !session) {
        if (!(flags & F_FIN)) frame(F_FIN, ses, 0, NULL, 0);
        return;
    }
    heard_at = now_ms();
    if (flags & F_FIN) { close_session("by the PC", 0); return; }
    if ((uint8_t) (ack - tx_base) <= (uint8_t) (tx_next - tx_base) && ack != tx_base) {
        tx_base = ack;
        sent_at = now_ms();
    }
    if ((flags & F_NAK) && tx_base != tx_next && to_tty.len < FRAME) resend();
    if (flags & F_PING) frame(0, session, 0, NULL, 0);
    if (!(flags & F_DATA)) return;
    if ((uint8_t) seq == rx_next && to_sock.len + n <= to_sock.cap) {
        put(&to_sock, f + HDR, n);
        rx_next++;
        naked = 0;
        frame(0, session, 0, NULL, 0);
    } else if ((uint8_t) (rx_next - seq) <= WINDOW && (uint8_t) seq != rx_next) {
        frame(0, session, 0, NULL, 0);                  /* had it: the confirmation got lost */
    } else if (!naked || now_ms() - nak_at > rto()) {
        frame(F_NAK, session, 0, NULL, 0);
        naked = 1;
        nak_at = now_ms();
    }
}

static void parse(int port) {
    size_t i = 0;
    while (from_tty.len - i >= HDR + 4) {
        const uint8_t *f = from_tty.d + i;
        int n = f[6] | f[7] << 8;
        if (f[0] != 0xa5 || f[1] != 0x5a || n > MAXDATA) { i++; continue; }
        if (from_tty.len - i < (size_t) HDR + n + 4) break;
        uint32_t c = f[HDR + n] | f[HDR + n + 1] << 8 | f[HDR + n + 2] << 16 | (uint32_t) f[HDR + n + 3] << 24;
        if (c != crc32(f + 2, HDR - 2 + n)) { bad++; i++; continue; }
        received(f, n, port);
        i += HDR + n + 4;
    }
    drop(&from_tty, i);
}

static speed_t speed(int b) {
    switch (b) {
        case 115200: return B115200;
        case 230400: return B230400;
        case 460800: return B460800;
        case 921600: return B921600;
        case 1500000: return B1500000;
        case 2000000: return B2000000;
        case 3000000: return B3000000;
        default: return 0;
    }
}

int main(int argc, char **argv) {
    const char *dev = argc > 1 ? argv[1] : "/dev/ttyPS1";
    int port = argc > 3 ? atoi(argv[3]) : 5555;
    struct termios t;

    if (argc > 2) baud = atoi(argv[2]);
    if (!speed(baud)) { LOG("baud rate %d not supported", baud); return 1; }
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
    to_tty = (struct buf) {malloc(4 * WINDOW * FRAME), 0, 4 * WINDOW * FRAME};
    from_tty = (struct buf) {malloc(8 * FRAME), 0, 8 * FRAME};
    to_sock = (struct buf) {malloc(SOCKBUF), 0, SOCKBUF};
    if (!to_tty.d || !from_tty.d || !to_sock.d) return 1;

    tty = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (tty < 0 || tcgetattr(tty, &t)) { LOG("%s: %s", dev, strerror(errno)); return 1; }
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~(CRTSCTS | CSTOPB | PARENB);
    cfsetspeed(&t, speed(baud));
    if (tcsetattr(tty, TCSANOW, &t)) { LOG("%s: %s", dev, strerror(errno)); return 1; }
    tcflush(tty, TCIOFLUSH);
    LOG("%s, %d baud, adbd on port %d", dev, baud, port);

    for (;;) {
        uint8_t used = tx_next - tx_base;
        struct pollfd p[2] = {{.fd = tty, .events = POLLIN | (to_tty.len ? POLLOUT : 0)}, {.fd = sock}};
        if (used < WINDOW) p[1].events |= POLLIN;
        if (to_sock.len) p[1].events |= POLLOUT;
        /* no work at all without a session: wait for the PC */
        if (poll(p, sock >= 0 ? 2 : 1, session && used ? 20 : -1) < 0 && errno != EINTR) return 1;

        if (p[0].revents & (POLLERR | POLLNVAL)) { LOG("%s: gone", dev); return 1; }
        if (p[0].revents & POLLIN) {
            ssize_t n = read(tty, from_tty.d + from_tty.len, from_tty.cap - from_tty.len);
            if (n > 0) { from_tty.len += n; parse(port); }
        }
        if (sock >= 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR)) && (uint8_t) (tx_next - tx_base) < WINDOW) {
            uint8_t *d = win[tx_next % WINDOW].d;
            ssize_t n = read(sock, d, MAXDATA);
            if (n > 0) {
                win[tx_next % WINDOW].len = n;
                if (tx_next == tx_base) sent_at = now_ms();
                frame(F_DATA, session, tx_next, d, n);
                tx_next++;
            } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
                close_session("by adbd", 1);
            }
        }
        if (sock >= 0 && to_sock.len) {
            ssize_t n = write(sock, to_sock.d, to_sock.len);
            if (n > 0) drop(&to_sock, n);
            else if (n < 0 && errno != EAGAIN && errno != EINTR) close_session("adbd gone", 1);
        }
        if (session && tx_base != tx_next && now_ms() - heard_at > 10000) close_session("the PC is silent", 1);
        if (session && tx_base != tx_next && !to_tty.len && now_ms() - sent_at > rto()) resend();
        if (to_tty.len) {
            ssize_t n = write(tty, to_tty.d, to_tty.len);
            if (n > 0) drop(&to_tty, n);
        }
    }
}
