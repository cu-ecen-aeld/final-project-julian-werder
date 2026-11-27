/*
 * fakenode: bl_core on a RAM "flash" behind a raw CAN socket, standing in for
 * the NUCLEO in the QEMU test of canflash.
 *
 *   fakenode [-i vcan0] [-n node] [-f offset]
 *     -f offset  programWord fails at this app offset (the bad case)
 *
 * Erase fills the RAM flash with 0xFF. Programming a word that is not all 0xFF
 * with different bytes fails, like real flash. Sends the announce at start,
 * answers HELLO at any time, and on RUN prints `RUN size=<n> crc=<8 hex>` (from
 * the app record it wrote) and exits 0.
 */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bl_core.h"
#include "blproto.h"

#define DEFAULT_IFACE "vcan0"
#define DEFAULT_NODE 1
#define NO_FAIL_OFFSET 0xFFFFFFFFu
#define ERASED_BYTE 0xFFu

typedef struct {
    uint8_t mem[BL_APP_REGION_SIZE];
    uint32_t failOff;
} FakeFlash_t;

static FakeFlash_t gFlash;

/* Fills the RAM flash with 0xFF. Returns 0. */
static int fakeErase(void *ctx)
{
    FakeFlash_t *fl = ctx;

    memset(fl->mem, ERASED_BYTE, sizeof(fl->mem));
    return 0;
}

/* Programs one word at off. Returns 0, or -1 at the -f offset, out of range, or on a non-erased word with other bytes. */
static int fakeProgram(void *ctx, uint32_t off, const uint8_t w[32])
{
    FakeFlash_t *fl = ctx;
    uint32_t i;
    int erased = 1;

    if (off == fl->failOff || off > BL_RECORD_OFFSET) {
        return -1;
    }
    for (i = 0; i < BL_WORD_SIZE; i++) {
        if (fl->mem[off + i] != ERASED_BYTE) {
            erased = 0;
        }
    }
    if (!erased && memcmp(fl->mem + off, w, BL_WORD_SIZE) != 0) {
        return -1;
    }
    memcpy(fl->mem + off, w, BL_WORD_SIZE);
    return 0;
}

/* Returns the readable view of the app region. */
static const uint8_t *fakeBase(void *ctx)
{
    FakeFlash_t *fl = ctx;

    return fl->mem;
}

/* Opens a raw CAN socket on iface filtered to BL_ID_CMD(node) and BL_ID_DATA(node). Returns the fd or -1. */
static int openSocket(const char *iface, uint8_t node)
{
    struct ifreq ifr;
    struct sockaddr_can addr;
    struct can_filter flt[2];
    int fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);

    if (fd < 0) {
        fprintf(stderr, "fakenode: socket: %s\n", strerror(errno));
        return -1;
    }
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, iface, IFNAMSIZ - 1);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
        fprintf(stderr, "fakenode: interface %s: %s\n", iface, strerror(errno));
        close(fd);
        return -1;
    }
    flt[0].can_id = BL_ID_CMD(node);
    flt[0].can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
    flt[1].can_id = BL_ID_DATA(node);
    flt[1].can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
    if (setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, flt, sizeof(flt)) < 0) {
        fprintf(stderr, "fakenode: CAN_RAW_FILTER: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "fakenode: bind %s: %s\n", iface, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

/* Sends f. Returns 0, or -1 with the error printed. */
static int sendFrame(int fd, const BlFrame_t *f)
{
    struct can_frame cf;
    ssize_t n;

    memset(&cf, 0, sizeof(cf));
    cf.can_id = f->id;
    cf.can_dlc = f->dlc;
    memcpy(cf.data, f->data, sizeof(cf.data));
    n = write(fd, &cf, sizeof(cf));
    if (n != (ssize_t)sizeof(cf)) {
        fprintf(stderr, "fakenode: send: %s\n", n < 0 ? strerror(errno) : "short write");
        return -1;
    }
    return 0;
}

/* Entry point. Returns 0 after RUN, 1 on an error, 2 on a usage error. */
int main(int argc, char **argv)
{
    const char *iface = DEFAULT_IFACE;
    int node = DEFAULT_NODE;
    uint32_t failOff = NO_FAIL_OFFSET;
    BlFlashOps_t ops;
    BlCore_t core;
    BlFrame_t rx;
    BlFrame_t tx;
    struct can_frame cf;
    uint32_t size;
    uint32_t crc;
    char *end;
    ssize_t n;
    int fd;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            iface = argv[++i];
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            node = (int)strtol(argv[++i], &end, 0);
            if (*end != '\0' || node < 0 || node > (int)BL_NODE_MAX) {
                fprintf(stderr, "fakenode: node must be 0..%u\n", BL_NODE_MAX);
                return 2;
            }
        } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            failOff = (uint32_t)strtoul(argv[++i], &end, 0);
            if (*end != '\0') {
                fprintf(stderr, "fakenode: bad offset\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: fakenode [-i vcan0] [-n node] [-f offset]\n");
            return 2;
        }
    }

    gFlash.failOff = failOff;
    memset(gFlash.mem, ERASED_BYTE, sizeof(gFlash.mem));
    ops.eraseApp = fakeErase;
    ops.programWord = fakeProgram;
    ops.appBase = fakeBase;
    ops.ctx = &gFlash;
    blCoreInit(&core, &ops, (uint8_t)node);

    fd = openSocket(iface, (uint8_t)node);
    if (fd < 0) {
        return 1;
    }
    blCoreAnnounce(&core, &tx);
    if (sendFrame(fd, &tx) != 0) {
        close(fd);
        return 1;
    }
    printf("fakenode: node %d on %s, failing offset %s\n", node, iface, failOff == NO_FAIL_OFFSET ? "none" : "set");
    fflush(stdout);

    for (;;) {
        n = read(fd, &cf, sizeof(cf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "fakenode: recv: %s\n", strerror(errno));
            close(fd);
            return 1;
        }
        if (n != (ssize_t)sizeof(cf)) {
            continue;
        }
        rx.id = cf.can_id & CAN_SFF_MASK;
        rx.dlc = cf.can_dlc;
        memcpy(rx.data, cf.data, sizeof(rx.data));
        if (blCoreOnFrame(&core, &rx, &tx) == 1) {
            if (sendFrame(fd, &tx) != 0) {
                close(fd);
                return 1;
            }
        }
        if (blCoreRunRequested(&core)) {
            if (blRecordParse(gFlash.mem + BL_RECORD_OFFSET, &size, &crc) != 0) {
                fprintf(stderr, "fakenode: RUN without a valid record\n");
                close(fd);
                return 1;
            }
            printf("RUN size=%" PRIu32 " crc=%08" PRIx32 "\n", size, crc);
            fflush(stdout);
            close(fd);
            return 0;
        }
    }
}
