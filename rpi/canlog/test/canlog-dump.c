/*
 * canlog-dump: read frames from /dev/canlog and print them, candump style.
 *
 *   canlog-dump [-n max] [-q] [-s] [-c]
 *     -n max  stop after max frames (default: until interrupted)
 *     -q      don't print frames; check cansend-seq numbering instead and
 *             report how many were in order
 *     -s      print the module's counters (CANLOG_IOC_GET_STATS) and exit
 *     -c      clear the ring and counters (CANLOG_IOC_CLEAR) and exit
 * Reads non-blocking once max is set and the ring runs dry, so a test never
 * hangs.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "../canlog.h"

#define CANLOG_DEV "/dev/canlog"
#define READ_BATCH 64
#define IDLE_TIMEOUT_MS 2000 /* with -n: give up after this long with no frames */
#define NS_PER_SEC 1000000000ULL
#define CAN_EFF_FLAG_BIT 0x80000000U
#define CAN_EFF_MASK_BITS 0x1FFFFFFFU
#define CAN_SFF_MASK_BITS 0x7FFU

static int printStats(int fd)
{
    struct canlog_stats st;
    if (ioctl(fd, CANLOG_IOC_GET_STATS, &st) < 0)
    {
        perror("CANLOG_IOC_GET_STATS");
        return 1;
    }
    printf("received=%llu dropped=%llu ignored=%llu filtered=%llu buffered=%u capacity=%u\n",
           (unsigned long long)st.received, (unsigned long long)st.dropped,
           (unsigned long long)st.ignored, (unsigned long long)st.filtered, st.buffered,
           st.capacity);
    return 0;
}

int main(int argc, char **argv)
{
    unsigned long max = 0;
    int quiet = 0, opt;
    int stats = 0, clear = 0;

    while ((opt = getopt(argc, argv, "n:qsc")) != -1)
    {
        switch (opt)
        {
        case 'n': max = strtoul(optarg, NULL, 0); break;
        case 'q': quiet = 1; break;
        case 's': stats = 1; break;
        case 'c': clear = 1; break;
        default: fprintf(stderr, "usage: %s [-n max] [-q] [-s] [-c]\n", argv[0]); return 2;
        }
    }

    int fd = open(CANLOG_DEV, O_RDONLY | (max ? O_NONBLOCK : 0));
    if (fd < 0)
    {
        perror(CANLOG_DEV);
        return 1;
    }
    if (stats)
    {
        return printStats(fd);
    }
    if (clear)
    {
        if (ioctl(fd, CANLOG_IOC_CLEAR) < 0)
        {
            perror("CANLOG_IOC_CLEAR");
            return 1;
        }
        return 0;
    }

    struct canlog_record recs[READ_BATCH];
    unsigned long total = 0, in_order = 0;
    uint32_t expect = 0;

    while (!max || total < max)
    {
        ssize_t r = read(fd, recs, sizeof(recs));
        if (r < 0 && errno == EAGAIN)
        {
            struct pollfd p = {.fd = fd, .events = POLLIN};
            if (poll(&p, 1, IDLE_TIMEOUT_MS) == 0)
            {
                break; /* idle: nothing more coming */
            }
            continue;
        }
        if (r <= 0)
        {
            perror("read");
            return 1;
        }
        for (size_t i = 0; i < (size_t)r / sizeof(recs[0]) && (!max || total < max); i++, total++)
        {
            const struct canlog_record *c = &recs[i];
            if (quiet)
            {
                uint32_t seq;
                memcpy(&seq, c->data, sizeof(seq));
                in_order += (c->len == 8 && seq == expect);
                expect = seq + 1;
                continue;
            }
            const int eff = (c->can_id & CAN_EFF_FLAG_BIT) != 0;
            printf("(%llu.%06llu) %0*X [%u]", (unsigned long long)(c->timestamp_ns / NS_PER_SEC),
                   (unsigned long long)((c->timestamp_ns % NS_PER_SEC) / 1000), eff ? 8 : 3,
                   c->can_id & (eff ? CAN_EFF_MASK_BITS : CAN_SFF_MASK_BITS), c->len);
            for (unsigned b = 0; b < c->len; b++)
            {
                printf(" %02X", c->data[b]);
            }
            printf("\n");
        }
    }
    if (quiet)
    {
        printf("read %lu frames, %lu in sequence\n", total, in_order);
    }
    close(fd);
    return 0;
}
