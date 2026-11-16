/*
 * cansend-seq: send N classic CAN frames on an interface, numbered 0..N-1 in
 * the first 4 payload bytes (little endian), for testing canlog without
 * can-utils.
 *
 *   cansend-seq <ifname> <count> [gap_us]
 *
 * Frame i: standard id 0x100 + (i % 0x100), 8 bytes: seq (4), 0xCA 0xFE 0x00 i&0xFF.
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

#define SEQ_BASE_ID 0x100U
#define SEQ_ID_SPAN 0x100U

int main(int argc, char **argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s <ifname> <count> [gap_us]\n", argv[0]);
        return 2;
    }
    const char *ifname   = argv[1];
    const unsigned count = (unsigned)strtoul(argv[2], NULL, 0);
    const unsigned gap   = (argc > 3) ? (unsigned)strtoul(argv[3], NULL, 0) : 0;

    int s = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (s < 0)
    {
        perror("socket");
        return 1;
    }
    struct sockaddr_can addr = {.can_family = AF_CAN, .can_ifindex = (int)if_nametoindex(ifname)};
    if (addr.can_ifindex == 0 || bind(s, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror(ifname);
        return 1;
    }

    unsigned sent = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        struct can_frame f = {.can_id = SEQ_BASE_ID + (i % SEQ_ID_SPAN), .len = 8};
        memcpy(f.data, &i, sizeof(i));
        f.data[4] = 0xCA;
        f.data[5] = 0xFE;
        f.data[7] = (uint8_t)i;
        while (write(s, &f, sizeof(f)) != (ssize_t)sizeof(f))
        {
            if (errno != ENOBUFS)
            {
                perror("write");
                return 1;
            }
            usleep(100); /* tx queue full: back off and retry */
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
