/*
 * canloss: measure how many frames of a numbered burst make it through the CAN
 * interface, the canlog module and canlogd to a TCP client.
 *
 *   canloss [-i can0] [-H host] [-p 9000] -r <fps> -n <count> [--no-trigger]
 *     -i ifname     CAN interface that carries the burst (default can0)
 *     -H host       canlogd's address (default 127.0.0.1)
 *     -p port       canlogd's TCP port (default 9000)
 *     -r fps        burst rate in frames per second (1..65535)
 *     -n count      burst length in frames
 *     --no-trigger  do not send the start frame; something else sends the burst
 *                   (QEMU: a program on vcan0 stands in for the emulator, -r is not needed)
 *
 * It connects to the stream first, then sends the emulator's control frame (ID 0x7F0: byte 0 = 1
 * start, bytes 1-2 = fps LE, bytes 3-6 = count LE) on a raw CAN socket. The emulator answers with
 * frames of ID 0x7F1 whose bytes 0-3 are a sequence number from 0 (LE). canloss reads the lines
 * canlogd streams, takes the 0x7F1 ones and counts received, missing (sequence numbers never seen,
 * including the tail up to count-1), duplicates and out of order. It stops when `count` different
 * sequence numbers have arrived or 2 s pass without a new 0x7F1 line.
 *
 * Then it prints the canlog `dropped` counter and the interface's rx_dropped and rx_over_errors,
 * each as the absolute value and the change during the run, so loss in the MCP2515 driver shows
 * separately from loss in canlog. A counter that cannot be read is reported, not fatal.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <netdb.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "canlog.h"

#define CANLOG_DEV "/dev/canlog"
#define DEFAULT_IFACE "can0"
#define DEFAULT_HOST "127.0.0.1"
#define DEFAULT_PORT "9000"
#define BURST_CTRL_ID 0x7F0U
#define BURST_DATA_ID_STR "7F1"
#define BURST_CMD_START 1
#define CTRL_FRAME_LEN 7
#define MAX_FPS 65535UL
#define MAX_COUNT 1000000UL // the seen-bitmap in main() is sized for this
#define IDLE_MS 2000
#define MS_PER_S 1000
#define NS_PER_MS 1000000L
#define RX_BYTES 4096
#define LINE_MAX_BYTES 256
#define FIRST_DATA_BYTES 4
#define COUNTER_NA (-1LL)

struct counters
{
    long long canlogDropped;
    long long rxDropped;
    long long rxOverErrors;
};

struct tally
{
    uint32_t received, duplicates, outOfOrder, stray, unique;
    uint32_t highest; // largest sequence number seen so far
    int any;
};

static long long msSince(const struct timespec *t0)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)(now.tv_sec - t0->tv_sec) * MS_PER_S + (now.tv_nsec - t0->tv_nsec) / NS_PER_MS;
}

// Connects to host:port over IPv4. Returns the fd or -1 with the reason printed.
static int connectTcp(const char *host, const char *port)
{
    struct addrinfo hints, *res, *ai;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host, port, &hints, &res);
    if (rc != 0)
    {
        fprintf(stderr, "canloss: %s: %s\n", host, gai_strerror(rc));
        return -1;
    }
    int fd = -1;
    for (ai = res; ai != NULL; ai = ai->ai_next)
    {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0)
        {
            continue;
        }
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
        {
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0)
    {
        fprintf(stderr, "canloss: connect %s:%s: %s\n", host, port, strerror(errno));
    }
    return fd;
}

// Sends the 0x7F0 start-burst control frame on a raw CAN socket. Returns 0 or -1 with the reason printed.
static int sendTrigger(const char *iface, unsigned fps, unsigned long count)
{
    int s = socket(PF_CAN, SOCK_RAW | SOCK_CLOEXEC, CAN_RAW);
    if (s < 0)
    {
        fprintf(stderr, "canloss: CAN socket: %s\n", strerror(errno));
        return -1;
    }
    struct sockaddr_can addr;
    memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = (int)if_nametoindex(iface);
    if (addr.can_ifindex == 0)
    {
        fprintf(stderr, "canloss: %s: no such interface\n", iface);
        close(s);
        return -1;
    }
    // this socket only sends: an empty filter list stops it queueing every frame on the bus
    if (setsockopt(s, SOL_CAN_RAW, CAN_RAW_FILTER, NULL, 0) < 0 ||
        bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        fprintf(stderr, "canloss: %s: %s\n", iface, strerror(errno));
        close(s);
        return -1;
    }
    struct can_frame f;
    memset(&f, 0, sizeof(f));
    f.can_id = BURST_CTRL_ID;
    f.can_dlc = CTRL_FRAME_LEN;
    f.data[0] = BURST_CMD_START;
    f.data[1] = (uint8_t)(fps & 0xFF);
    f.data[2] = (uint8_t)(fps >> 8);
    for (int i = 0; i < 4; i++)
    {
        f.data[3 + i] = (uint8_t)(count >> (8 * i));
    }
    if (write(s, &f, sizeof(f)) != (ssize_t)sizeof(f))
    {
        fprintf(stderr, "canloss: send start frame on %s: %s\n", iface, strerror(errno));
        close(s);
        return -1;
    }
    close(s);
    return 0;
}

// Reads one counter file. Returns COUNTER_NA if it cannot be read.
static long long readSysfs(const char *iface, const char *name)
{
    char path[128], buf[32];
    snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/%s", iface, name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return COUNTER_NA;
    }
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
    {
        return COUNTER_NA;
    }
    buf[n] = '\0';
    char *end;
    errno = 0;
    long long v = strtoll(buf, &end, 10);
    return (end == buf || errno != 0) ? COUNTER_NA : v;
}

static long long readCanlogDropped(void)
{
    int fd = open(CANLOG_DEV, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
    {
        return COUNTER_NA;
    }
    struct canlog_stats st;
    long long v = ioctl(fd, CANLOG_IOC_GET_STATS, &st) < 0 ? COUNTER_NA : (long long)st.dropped;
    close(fd);
    return v;
}

static void readCounters(const char *iface, struct counters *c)
{
    c->canlogDropped = readCanlogDropped();
    c->rxDropped = readSysfs(iface, "rx_dropped");
    c->rxOverErrors = readSysfs(iface, "rx_over_errors");
}

static void printCounter(const char *label, long long before, long long after)
{
    if (before == COUNTER_NA || after == COUNTER_NA)
    {
        printf("%s=unavailable\n", label);
    }
    else
    {
        printf("%s=%lld (+%lld during the run)\n", label, after, after - before);
    }
}

// Parses one stream line "(sec.usec) ID [len] b0 b1 ..." and counts it if it is a 0x7F1 burst line
static void countLine(const char *line, uint32_t count, uint8_t *seen, struct tally *t)
{
    unsigned long long sec, usec;
    char id[16];
    unsigned len, b[FIRST_DATA_BYTES];

    int n = sscanf(line, "(%llu.%llu) %15s [%u] %x %x %x %x", &sec, &usec, id, &len, &b[0], &b[1], &b[2], &b[3]);
    if (n != 4 + FIRST_DATA_BYTES || strcmp(id, BURST_DATA_ID_STR) != 0 || len < FIRST_DATA_BYTES)
    {
        return;
    }
    uint32_t seq = b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
    t->received++;
    if (seq >= count)
    {
        t->stray++;
        return;
    }
    if (seen[seq / 8] & (1U << (seq % 8)))
    {
        t->duplicates++;
        return;
    }
    seen[seq / 8] |= (uint8_t)(1U << (seq % 8));
    t->unique++;
    if (t->any && seq < t->highest)
    {
        t->outOfOrder++;
    }
    else
    {
        t->highest = seq;
    }
    t->any = 1;
}

static void usage(const char *prog)
{
    fprintf(stderr, "usage: %s [-i can0] [-H host] [-p 9000] -r <fps> -n <count> [--no-trigger]\n", prog);
}

int main(int argc, char **argv)
{
    const char *iface = DEFAULT_IFACE, *host = DEFAULT_HOST, *port = DEFAULT_PORT;
    unsigned long fps = 0, count = 0;
    int noTrigger = 0, opt;
    char *end;
    static const struct option longOpts[] = {{"no-trigger", no_argument, NULL, 't'}, {NULL, 0, NULL, 0}};

    while ((opt = getopt_long(argc, argv, "i:H:p:r:n:", longOpts, NULL)) != -1)
    {
        switch (opt)
        {
        case 'i': iface = optarg; break;
        case 'H': host = optarg; break;
        case 'p': port = optarg; break;
        case 'r':
            fps = strtoul(optarg, &end, 0);
            if (*optarg == '\0' || *end != '\0')
            {
                fprintf(stderr, "canloss: bad -r value: %s\n", optarg);
                return 2;
            }
            break;
        case 'n':
            count = strtoul(optarg, &end, 0);
            if (*optarg == '\0' || *end != '\0')
            {
                fprintf(stderr, "canloss: bad -n value: %s\n", optarg);
                return 2;
            }
            break;
        case 't': noTrigger = 1; break;
        default: usage(argv[0]); return 2;
        }
    }
    if (count == 0 || count > MAX_COUNT || (!noTrigger && (fps == 0 || fps > MAX_FPS)))
    {
        fprintf(stderr, "canloss: -n must be 1..%lu and, unless --no-trigger, -r 1..%lu\n", MAX_COUNT, MAX_FPS);
        usage(argv[0]);
        return 2;
    }

    uint8_t seen[(MAX_COUNT + 7) / 8];
    memset(seen, 0, sizeof(seen));
    struct tally t;
    memset(&t, 0, sizeof(t));
    struct counters before, after;

    // connect first so no burst line can go out before the stream is attached
    int fd = connectTcp(host, port);
    if (fd < 0)
    {
        return 1;
    }
    readCounters(iface, &before);
    if (!noTrigger && sendTrigger(iface, (unsigned)fps, count) < 0)
    {
        close(fd);
        return 1;
    }

    char rx[RX_BYTES], line[LINE_MAX_BYTES];
    size_t lineLen = 0;
    int eof = 0, lineTooLong = 0;
    struct timespec lastNew;
    clock_gettime(CLOCK_MONOTONIC, &lastNew);
    uint32_t seenBefore = 0;

    while (t.unique < count && !eof)
    {
        long long left = IDLE_MS - msSince(&lastNew);
        if (left <= 0)
        {
            break;
        }
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int pr = poll(&p, 1, (int)left);
        if (pr < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            fprintf(stderr, "canloss: poll: %s\n", strerror(errno));
            close(fd);
            return 1;
        }
        if (pr == 0)
        {
            break;
        }
        ssize_t r = recv(fd, rx, sizeof(rx), 0);
        if (r < 0)
        {
            if (errno == EINTR || errno == EAGAIN)
            {
                continue;
            }
            fprintf(stderr, "canloss: recv: %s\n", strerror(errno));
            close(fd);
            return 1;
        }
        if (r == 0)
        {
            eof = 1;
            break;
        }
        for (ssize_t i = 0; i < r; i++)
        {
            if (rx[i] != '\n')
            {
                if (lineLen < sizeof(line) - 1)
                {
                    line[lineLen++] = rx[i];
                }
                else
                {
                    lineTooLong = 1;
                }
                continue;
            }
            line[lineLen] = '\0';
            if (!lineTooLong)
            {
                countLine(line, (uint32_t)count, seen, &t);
            }
            lineLen = 0;
            lineTooLong = 0;
        }
        if (t.received != seenBefore)
        {
            seenBefore = t.received;
            clock_gettime(CLOCK_MONOTONIC, &lastNew);
        }
    }
    close(fd);
    readCounters(iface, &after);

    printf("expected=%lu\n", count);
    printf("received=%u missing=%lu duplicates=%u out_of_order=%u\n", t.received, count - t.unique, t.duplicates,
           t.outOfOrder);
    if (t.stray != 0)
    {
        printf("note: %u 0x7F1 lines had a sequence number >= %lu and were not counted\n", t.stray, count);
    }
    if (eof)
    {
        printf("note: canlogd closed the connection before the burst was complete\n");
    }
    printCounter("canlog dropped", before.canlogDropped, after.canlogDropped);
    printCounter("rx_dropped", before.rxDropped, after.rxDropped);
    printCounter("rx_over_errors", before.rxOverErrors, after.rxOverErrors);
    return 0;
}
