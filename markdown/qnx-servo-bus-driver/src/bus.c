/* bus.c - STS bus transport and transactions.
 * Builds on QNX 8.0 (qcc) and on macOS/Linux (cc). The only QNX-specific
 * part is readcond(), which gives a serial read a timeout in one call.
 * SPDX-License-Identifier: Apache-2.0
 */
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#if defined(__QNXNTO__)
#define _QNX_SOURCE /* readcond() is a QNX extension, hidden by _POSIX_C_SOURCE alone */
#endif
#include "bus.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_TIMEOUT_MS 100
#define DEFAULT_ATTEMPTS 3

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int open_tcp(const char *hostport)
{
    char host[128];
    const char *colon = strrchr(hostport, ':');
    if (!colon || (size_t)(colon - hostport) >= sizeof(host))
        return -EINVAL;
    memcpy(host, hostport, (size_t)(colon - hostport));
    host[colon - hostport] = '\0';

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, colon + 1, &hints, &res) != 0 || !res)
        return -EHOSTUNREACH;
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -errno;
    }
    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        int e = errno;
        close(fd);
        freeaddrinfo(res);
        return -e;
    }
    freeaddrinfo(res);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

static int open_serial(const char *spec)
{
    char path[128];
    long baud = 0;
    const char *comma = strchr(spec, ',');
    size_t plen = comma ? (size_t)(comma - spec) : strlen(spec);
    if (plen >= sizeof(path))
        return -EINVAL;
    memcpy(path, spec, plen);
    path[plen] = '\0';
    if (comma && strncmp(comma, ",baud=", 6) == 0)
        baud = strtol(comma + 6, NULL, 10);

    int fd = open(path, O_RDWR | O_NOCTTY);
    if (fd < 0)
        return -errno;
    struct termios t;
    if (tcgetattr(fd, &t) != 0) {
        int e = errno;
        close(fd);
        return -e;
    }
    /* Raw 8N1: no echo, no line editing, no CR/LF translation, no flow control. */
    t.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON | IXOFF);
    t.c_oflag &= ~(tcflag_t)OPOST;
    t.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CSTOPB);
    t.c_cflag |= CS8 | CLOCAL | CREAD;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (baud > 0) {
#if defined(__QNXNTO__)
        /* On QNX, speed_t is the baud rate itself. */
        cfsetispeed(&t, (speed_t)baud);
        cfsetospeed(&t, (speed_t)baud);
#else
        speed_t s = 0;
        if (baud == 115200) s = B115200;
#ifdef B1000000
        else if (baud == 1000000) s = B1000000;
#endif
        if (!s) {
            close(fd);
            return -EINVAL;
        }
        cfsetispeed(&t, s);
        cfsetospeed(&t, s);
#endif
    }
    if (tcsetattr(fd, TCSANOW, &t) != 0) {
        int e = errno;
        close(fd);
        return -e;
    }
    tcflush(fd, TCIOFLUSH);
    return fd;
}

int sts_bus_open(sts_bus_t *bus, const char *spec)
{
    memset(bus, 0, sizeof(*bus));
    bus->fd = -1;
    bus->timeout_ms = DEFAULT_TIMEOUT_MS;
    bus->max_attempts = DEFAULT_ATTEMPTS;
    sts_parser_init(&bus->parser);
    int fd;
    if (strncmp(spec, "tcp:", 4) == 0) {
        fd = open_tcp(spec + 4);
        bus->is_tty = 0;
    } else {
        fd = open_serial(spec);
        bus->is_tty = 1;
    }
    if (fd < 0)
        return fd;
    bus->fd = fd;
    return 0;
}

void sts_bus_close(sts_bus_t *bus)
{
    if (bus->fd >= 0)
        close(bus->fd);
    bus->fd = -1;
}

static int write_all(int fd, const uint8_t *p, size_t n)
{
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return -errno;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* Read whatever arrives within wait_ms. Returns bytes read, 0 on timeout, -errno. */
static ssize_t read_some(sts_bus_t *bus, uint8_t *buf, size_t cap, int wait_ms)
{
    if (wait_ms < 0)
        wait_ms = 0;
#if defined(__QNXNTO__)
    if (bus->is_tty) {
        /* readcond(fd, buf, n, min, time, timeout): return once >= min bytes have
         * arrived, or when `timeout` tenths of a second pass with none. */
        int tenths = (wait_ms + 99) / 100;
        if (tenths < 1)
            tenths = 1;
        ssize_t r = readcond(bus->fd, buf, cap, 1, 0, tenths);
        return r < 0 ? -errno : r;
    }
#endif
    struct pollfd pfd = { .fd = bus->fd, .events = POLLIN, .revents = 0 };
    int pr = poll(&pfd, 1, wait_ms);
    if (pr < 0)
        return errno == EINTR ? 0 : -errno;
    if (pr == 0)
        return 0;
    ssize_t r = read(bus->fd, buf, cap);
    if (r == 0)
        return -EPIPE; /* the other end closed the link */
    return r < 0 ? -errno : r;
}

/* Throw away bytes already queued, so a late reply cannot be taken for the next one. */
static void drain(sts_bus_t *bus)
{
    uint8_t junk[256];
    if (bus->is_tty)
        tcflush(bus->fd, TCIFLUSH);
    while (read_some(bus, junk, sizeof(junk), 0) > 0) {
    }
    sts_parser_reset(&bus->parser);
}

int sts_bus_txn(sts_bus_t *bus, uint8_t id, uint8_t instr,
                const uint8_t *params, uint8_t n, sts_packet_t *reply)
{
    uint8_t pkt[STS_MAX_PACKET];
    size_t len = sts_encode(pkt, sizeof(pkt), id, instr, params, n);
    if (!len)
        return -EINVAL;

    for (int attempt = 0; attempt < bus->max_attempts; attempt++) {
        if (attempt > 0) {
            bus->retries++;
            drain(bus);
        }
        int rc = write_all(bus->fd, pkt, len);
        if (rc < 0)
            return -EIO;
        bus->tx_packets++;
        if (id == STS_BROADCAST)
            return 0;

        long deadline = now_ms() + bus->timeout_ms;
        int bad_reply = 0;
        while (!bad_reply) {
            uint8_t rx[64];
            ssize_t r = read_some(bus, rx, sizeof(rx), (int)(deadline - now_ms()));
            if (r < 0)
                return -EIO;
            if (r == 0) {
                if (now_ms() >= deadline) {
                    bus->timeouts++;
                    break; /* next attempt */
                }
                continue;
            }
            for (ssize_t i = 0; i < r; i++) {
                sts_packet_t p;
                int fr = sts_parser_feed(&bus->parser, rx[i], &p);
                if (fr == -1) { /* corrupted reply: ask again at once */
                    bad_reply = 1;
                    break;
                }
                if (fr == 1) {
                    if (p.id != id) {
                        bus->stray_replies++;
                        continue;
                    }
                    bus->rx_packets++;
                    if (reply)
                        *reply = p;
                    /* Bytes after the reply (if any) are stale; drop them. */
                    sts_parser_reset(&bus->parser);
                    return 0;
                }
            }
        }
    }
    return -ETIMEDOUT;
}

int sts_ping(sts_bus_t *bus, uint8_t id)
{
    sts_packet_t r;
    return sts_bus_txn(bus, id, STS_PING, NULL, 0, &r);
}

int sts_read_regs(sts_bus_t *bus, uint8_t id, uint8_t addr, uint8_t len, uint8_t *out)
{
    uint8_t p[2] = { addr, len };
    sts_packet_t r;
    int rc = sts_bus_txn(bus, id, STS_READ, p, 2, &r);
    if (rc)
        return rc;
    if (r.n != len)
        return -EIO;
    memcpy(out, r.params, len);
    return r.code; /* servo ERR byte (0 = no error) */
}

int sts_write_regs(sts_bus_t *bus, uint8_t id, uint8_t addr, const uint8_t *data, uint8_t len)
{
    uint8_t p[STS_MAX_PARAMS];
    if ((size_t)len + 1u > sizeof(p))
        return -EINVAL;
    p[0] = addr;
    memcpy(&p[1], data, len);
    sts_packet_t r;
    return sts_bus_txn(bus, id, STS_WRITE, p, (uint8_t)(len + 1u), &r);
}

int sts_set_goal(sts_bus_t *bus, uint8_t id, uint16_t ticks)
{
    if (ticks > 4095u)
        return -ERANGE;
    uint8_t d[2] = { (uint8_t)(ticks & 0xFF), (uint8_t)(ticks >> 8) };
    return sts_write_regs(bus, id, STS_REG_GOAL, d, 2);
}

int sts_set_torque(sts_bus_t *bus, uint8_t id, int on)
{
    uint8_t d = on ? 1 : 0;
    return sts_write_regs(bus, id, STS_REG_TORQUE, &d, 1);
}

int sts_read_state(sts_bus_t *bus, uint8_t id, sts_state_t *st)
{
    uint8_t b[6] = {0};
    int rc = sts_read_regs(bus, id, STS_REG_POS, 6, b);
    if (rc < 0)
        return rc;
    st->pos = sts_u16(&b[0]);
    st->speed = sts_speed_from_raw(sts_u16(&b[2]));
    st->load = sts_load_from_raw(sts_u16(&b[4]));
    st->err = (uint8_t)rc;
    return 0;
}
