/*
 * sendburst: stands in for the emulator's burst on a vcan interface (QEMU): sends N classic CAN
 * frames with ID 0x7F1, bytes 0-3 = sequence number from 0 (little endian), bytes 4-7 = 0xA5, for
 * testing canloss with --no-trigger.
 *
 *   sendburst <ifname> <count> [gap_us]
 */
#include <errno.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define BURST_DATA_ID 0x7F1U
#define BURST_TAIL 0xA5
#define ENOBUFS_BACKOFF_US 100

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s <ifname> <count> [gap_us]\n", argv[0]);
        return 2;
    }
    const char *ifname = argv[1];
    const unsigned count = (unsigned)strtoul(argv[2], NULL, 0);
    const unsigned gap = (argc > 3) ? (unsigned)strtoul(argv[3], NULL, 0) : 0;

    int s = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (s < 0)
    {
        perror("socket");
        return 1;
    }
    /* this socket only sends: an empty filter list stops it queueing every frame on the bus */
    if (setsockopt(s, SOL_CAN_RAW, CAN_RAW_FILTER, NULL, 0) < 0)
    {
        perror("CAN_RAW_FILTER");
        close(s);
        return 1;
    }
    struct sockaddr_can addr = {.can_family = AF_CAN, .can_ifindex = (int)if_nametoindex(ifname)};
    if (addr.can_ifindex == 0 || bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror(ifname);
        close(s);
        return 1;
    }

    unsigned sent = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        struct can_frame f = {.can_id = BURST_DATA_ID, .len = 8};
        for (int b = 0; b < 4; b++)
        {
            f.data[b] = (uint8_t)(i >> (8 * b));
            f.data[4 + b] = BURST_TAIL;
        }
        while (write(s, &f, sizeof(f)) != (ssize_t)sizeof(f))
        {
            if (errno != ENOBUFS)
            {
                perror("write");
                close(s);
                return 1;
            }
            usleep(ENOBUFS_BACKOFF_US); /* tx queue full: back off and retry */
        }
        sent++;
        if (gap)
        {
            usleep(gap);
        }
    }
    printf("sent %u frames on %s\n", sent, ifname);
    close(s);
    return 0;
}
