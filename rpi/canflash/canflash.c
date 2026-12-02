/*
 * canflash: flash the NUCLEO over CAN through the bootloader (see
 * docs/reflash.md for the protocol).
 *
 *   canflash [-i can0] [-n node] <image.bin>
 *   canflash [-i can0] [-n node] --info
 *
 * Sends HELLO every 10 ms for up to 3 s until the node answers with an INFO or
 * an announce (the app resets on the first HELLO, the bootloader catches a
 * later one), pads the image to 32 bytes with 0xFF, then ERASE (30 s), WRITE
 * for every word (200 ms, 5 tries each), VERIFY (2 s) and RUN. Each step only
 * accepts a reply whose byte 0 is that step's command (WRITE also needs the
 * offset in the argument); anything else, such as INFO replies to queued HELLOs
 * or stale WRITE replies, is dropped. Exit 0 only after VERIFY and RUN replied OK.
 */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "blproto.h"

#define DEFAULT_IFACE "can0"
#define DEFAULT_NODE 1
#define HELLO_PERIOD_MS 10
#define HELLO_TOTAL_MS 3000
#define ERASE_TIMEOUT_MS 30000
#define WRITE_TIMEOUT_MS 200
#define WRITE_TRIES 5
#define VERIFY_TIMEOUT_MS 2000
#define RUN_TIMEOUT_MS 2000
#define PROGRESS_STEP_PCT 10
#define MS_PER_SEC 1000
#define NS_PER_MS 1000000L
#define BYTES_PER_KB 1024.0
#define DATA_FRAME_BYTES 8u

/* Result of waiting for one reply. */
#define WAIT_GOT 1
#define WAIT_TIMEOUT 0
#define WAIT_ERROR (-1)

static uint8_t gImage[BL_APP_MAX_SIZE + 1u];
/* -x: send and expect 29-bit IDs, for USB adapters that only pass extended frames */
static int gExtIds;

/* Returns the monotonic clock in milliseconds. */
static int64_t nowMs(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * MS_PER_SEC + ts.tv_nsec / NS_PER_MS;
}

/* Returns the name of a status code. */
static const char *statusName(unsigned st)
{
    static const char *const names[] = { "OK", "BAD_CMD", "RANGE", "FLASH", "CRC", "SEQ", "NO_APP" };

    if (st < sizeof(names) / sizeof(names[0])) {
        return names[st];
    }
    return "UNKNOWN";
}

/* Opens a raw CAN socket on iface that only receives BL_ID_RSP(node). Returns the fd or -1. */
static int openSocket(const char *iface, uint8_t node)
{
    struct ifreq ifr;
    struct sockaddr_can addr;
    struct can_filter flt;
    int fd;

    fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0) {
        fprintf(stderr, "canflash: socket: %s\n", strerror(errno));
        return -1;
    }
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, iface, IFNAMSIZ - 1);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
        fprintf(stderr, "canflash: interface %s: %s\n", iface, strerror(errno));
        close(fd);
        return -1;
    }
    if (gExtIds) {
        flt.can_id = BL_ID_RSP(node) | CAN_EFF_FLAG;
        flt.can_mask = CAN_EFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
    } else {
        flt.can_id = BL_ID_RSP(node);
        flt.can_mask = CAN_SFF_MASK | CAN_EFF_FLAG | CAN_RTR_FLAG;
    }
    if (setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, &flt, sizeof(flt)) < 0) {
        fprintf(stderr, "canflash: CAN_RAW_FILTER: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "canflash: bind %s: %s\n", iface, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

/* Sends f. Returns 0, or -1 with nothing printed and errno set (EIO on a short write). */
static int sendFrameQuiet(int fd, const BlFrame_t *f)
{
    struct can_frame cf;
    ssize_t n;

    memset(&cf, 0, sizeof(cf));
    cf.can_id = gExtIds ? (f->id | CAN_EFF_FLAG) : f->id;
    cf.can_dlc = f->dlc;
    memcpy(cf.data, f->data, sizeof(cf.data));
    n = write(fd, &cf, sizeof(cf));
    if (n != (ssize_t)sizeof(cf)) {
        if (n >= 0) {
            errno = EIO;
        }
        return -1;
    }
    return 0;
}

/* Sends f. Returns 0, or -1 with the error printed. */
static int sendFrame(int fd, const BlFrame_t *f)
{
    if (sendFrameQuiet(fd, f) != 0) {
        fprintf(stderr, "canflash: send: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

/*
 * Waits until deadline (monotonic ms) for one frame. Returns WAIT_GOT with f
 * filled, WAIT_TIMEOUT, or WAIT_ERROR with the error printed.
 */
static int recvFrame(int fd, int64_t deadline, BlFrame_t *f)
{
    struct pollfd p;
    struct can_frame cf;
    int64_t left;
    int rc;
    ssize_t n;

    for (;;) {
        left = deadline - nowMs();
        if (left < 0) {
            left = 0;
        }
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        rc = poll(&p, 1, (int)left);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "canflash: poll: %s\n", strerror(errno));
            return WAIT_ERROR;
        }
        if (rc == 0) {
            return WAIT_TIMEOUT;
        }
        n = read(fd, &cf, sizeof(cf));
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            fprintf(stderr, "canflash: recv: %s\n", strerror(errno));
            return WAIT_ERROR;
        }
        if (n != (ssize_t)sizeof(cf)) {
            continue;
        }
        f->id = cf.can_id & (gExtIds ? CAN_EFF_MASK : CAN_SFF_MASK);
        f->dlc = cf.can_dlc;
        memcpy(f->data, cf.data, sizeof(f->data));
        return WAIT_GOT;
    }
}

/*
 * HELLO phase: HELLO every 10 ms for up to 3 s until an INFO or announce.
 * Returns 0 with info filled, or -1 with the error printed.
 */
static int helloPhase(int fd, uint8_t node, BlInfo_t *info)
{
    BlFrame_t hello;
    BlFrame_t rx;
    int64_t start = nowMs();
    int64_t next;
    int rc;

    blPackHello(node, &hello);
    for (next = start; next < start + HELLO_TOTAL_MS; next += HELLO_PERIOD_MS) {
        /* ENOBUFS: TX queue full because no node ACKs yet. Not fatal here,
         * keep waiting until the deadline. */
        if (sendFrameQuiet(fd, &hello) != 0 && errno != ENOBUFS) {
            fprintf(stderr, "canflash: send: %s\n", strerror(errno));
            return -1;
        }
        for (;;) {
            rc = recvFrame(fd, next + HELLO_PERIOD_MS, &rx);
            if (rc == WAIT_ERROR) {
                return -1;
            }
            if (rc == WAIT_TIMEOUT) {
                break;
            }
            if (blParseInfo(&rx, node, info) == 0) {
                return 0;
            }
        }
    }
    fprintf(stderr, "canflash: HELLO failed: no INFO from node %u within %d ms "
                    "(is the board powered and on this bus? try its reset button)\n",
            (unsigned)node, HELLO_TOTAL_MS);
    return -1;
}

/*
 * Waits up to timeoutMs for the reply to cmd (for WRITE, with argument off).
 * Everything else is dropped. Returns WAIT_GOT with r filled, WAIT_TIMEOUT or WAIT_ERROR.
 */
static int waitReply(int fd, uint8_t node, uint8_t cmd, int checkArg, uint32_t arg, int timeoutMs, BlReply_t *r)
{
    BlFrame_t rx;
    int64_t deadline = nowMs() + timeoutMs;
    int rc;

    for (;;) {
        rc = recvFrame(fd, deadline, &rx);
        if (rc != WAIT_GOT) {
            return rc;
        }
        if (blParseReply(&rx, node, r) != 0 || r->cmd != cmd) {
            continue;
        }
        if (checkArg && r->arg != arg) {
            continue;
        }
        return WAIT_GOT;
    }
}

/* Prints the failure line for a step. */
static void failStep(const char *step, uint32_t off, const char *why, unsigned st)
{
    if (why != NULL) {
        fprintf(stderr, "canflash: %s failed at offset 0x%08" PRIx32 ": %s\n", step, off, why);
    } else {
        fprintf(stderr, "canflash: %s failed at offset 0x%08" PRIx32 ": status %s (%u)\n", step, off,
                statusName(st), st);
    }
}

/*
 * Sends the optional extra frames of one step (cmdFrame, then nData DATA
 * frames from data), then waits for the reply. Returns 0 on an OK reply, -1
 * after printing the failure.
 */
static int stepOnce(int fd, uint8_t node, const char *step, const BlFrame_t *cmdFrame, const uint8_t *data,
                    unsigned nData, int checkArg, uint32_t arg, int timeoutMs, uint32_t failOff, BlReply_t *r,
                    int *timedOut)
{
    BlFrame_t df;
    unsigned i;
    int rc;

    *timedOut = 0;
    if (sendFrame(fd, cmdFrame) != 0) {
        return -1;
    }
    for (i = 0; i < nData; i++) {
        blPackData(node, data + (size_t)i * DATA_FRAME_BYTES, &df);
        if (sendFrame(fd, &df) != 0) {
            return -1;
        }
    }
    rc = waitReply(fd, node, cmdFrame->data[0], checkArg, arg, timeoutMs, r);
    if (rc == WAIT_ERROR) {
        return -1;
    }
    if (rc == WAIT_TIMEOUT) {
        *timedOut = 1;
        return -1;
    }
    if (r->status != BL_ST_OK) {
        failStep(step, failOff, NULL, r->status);
        return -1;
    }
    return 0;
}

/* Runs a single-try step (ERASE, VERIFY, RUN). Returns 0 or -1 with the failure printed. */
static int simpleStep(int fd, uint8_t node, const char *step, const BlFrame_t *cmdFrame, int timeoutMs,
                      BlReply_t *r)
{
    int timedOut;

    if (stepOnce(fd, node, step, cmdFrame, NULL, 0, 0, 0, timeoutMs, 0, r, &timedOut) != 0) {
        if (timedOut) {
            failStep(step, 0, "no reply", 0);
        }
        return -1;
    }
    return 0;
}

/* Writes every word of image[0..size). Returns 0 or -1 with the failure printed. */
static int writeAll(int fd, uint8_t node, const uint8_t *image, uint32_t size)
{
    BlFrame_t wr;
    BlReply_t r;
    uint32_t off;
    uint32_t words = size / BL_WORD_SIZE;
    uint32_t done = 0;
    unsigned nextPct = PROGRESS_STEP_PCT;
    unsigned tries;
    int timedOut = 0;
    int ok;

    for (off = 0; off < size; off += BL_WORD_SIZE) {
        blPackWrite(node, off, &wr);
        ok = 0;
        for (tries = 0; tries < WRITE_TRIES && !ok; tries++) {
            if (stepOnce(fd, node, "WRITE", &wr, image + off, BL_DATA_PER_WORD, 1, off, WRITE_TIMEOUT_MS, off, &r,
                         &timedOut) == 0) {
                ok = 1;
            } else if (!timedOut) {
                return -1; /* error status or socket failure, already printed */
            }
        }
        if (!ok) {
            failStep("WRITE", off, "no reply after 5 tries", 0);
            return -1;
        }
        done++;
        while (nextPct <= 100u && (uint64_t)done * 100u >= (uint64_t)nextPct * words) {
            printf("  %u%% (%" PRIu32 " of %" PRIu32 " bytes)\n", nextPct, done * BL_WORD_SIZE, size);
            fflush(stdout);
            nextPct += PROGRESS_STEP_PCT;
        }
    }
    return 0;
}

/* Reads the image file into gImage. Returns its size, or -1 with the error printed (also if too big). */
static long readImage(const char *path)
{
    FILE *fp = fopen(path, "rb");
    size_t n;

    if (fp == NULL) {
        fprintf(stderr, "canflash: %s: %s\n", path, strerror(errno));
        return -1;
    }
    n = fread(gImage, 1, sizeof(gImage), fp);
    if (ferror(fp)) {
        fprintf(stderr, "canflash: %s: read error\n", path);
        fclose(fp);
        return -1;
    }
    fclose(fp);
    if (n > BL_APP_MAX_SIZE) {
        fprintf(stderr, "canflash: %s is larger than %u bytes, refusing\n", path, (unsigned)BL_APP_MAX_SIZE);
        return -1;
    }
    if (n == 0) {
        fprintf(stderr, "canflash: %s is empty, refusing\n", path);
        return -1;
    }
    return (long)n;
}

/* Prints usage. */
static void usage(void)
{
    fprintf(stderr, "usage: canflash [-i can0] [-n node] [-x] <image.bin>\n"
                    "       canflash [-i can0] [-n node] [-x] --info\n"
                    "  -x  use 29-bit IDs (adapters that only pass extended frames)\n");
}

/* Flashes gImage[0..size): ERASE, WRITE, VERIFY, RUN. Returns 0 or -1 with the failure printed. */
static int flashImage(int fd, uint8_t node, uint32_t size)
{
    BlFrame_t f;
    BlReply_t r;
    uint32_t crc = blCrc32(0, gImage, size);
    int64_t t0 = nowMs();
    double secs;

    printf("flashing %" PRIu32 " bytes, crc %08" PRIx32 "\n", size, crc);
    fflush(stdout);
    blPackErase(node, size, &f);
    if (simpleStep(fd, node, "ERASE", &f, ERASE_TIMEOUT_MS, &r) != 0) {
        return -1;
    }
    if (writeAll(fd, node, gImage, size) != 0) {
        return -1;
    }
    blPackVerify(node, crc, &f);
    if (simpleStep(fd, node, "VERIFY", &f, VERIFY_TIMEOUT_MS, &r) != 0) {
        return -1;
    }
    blPackRun(node, &f);
    if (simpleStep(fd, node, "RUN", &f, RUN_TIMEOUT_MS, &r) != 0) {
        return -1;
    }
    secs = (double)(nowMs() - t0) / MS_PER_SEC;
    if (secs <= 0.0) {
        secs = 0.001;
    }
    printf("done: size=%" PRIu32 " crc=%08" PRIx32 " time=%.2f s rate=%.1f KB/s\n", size, crc, secs,
           (double)size / BYTES_PER_KB / secs);
    return 0;
}

/* Entry point. Returns 0 on success, 1 on any failure or refusal, 2 on a usage error. */
int main(int argc, char **argv)
{
    const char *iface = DEFAULT_IFACE;
    const char *path = NULL;
    int node = DEFAULT_NODE;
    int infoOnly = 0;
    long len = 0;
    uint32_t size = 0;
    BlInfo_t info;
    char *end;
    int fd;
    int i;
    int rc;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            iface = argv[++i];
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            node = (int)strtol(argv[++i], &end, 0);
            if (*end != '\0' || node < 0 || node > (int)BL_NODE_MAX) {
                fprintf(stderr, "canflash: node must be 0..%u\n", BL_NODE_MAX);
                return 2;
            }
        } else if (strcmp(argv[i], "-x") == 0) {
            gExtIds = 1;
        } else if (strcmp(argv[i], "--info") == 0) {
            infoOnly = 1;
        } else if (argv[i][0] != '-' && path == NULL) {
            path = argv[i];
        } else {
            usage();
            return 2;
        }
    }
    if (infoOnly == (path != NULL)) {
        usage();
        return 2;
    }

    if (!infoOnly) {
        len = readImage(path);
        if (len < 0) {
            return 1;
        }
        size = ((uint32_t)len + BL_WORD_SIZE - 1u) / BL_WORD_SIZE * BL_WORD_SIZE;
        memset(gImage + len, 0xFF, size - (uint32_t)len);
    }

    fd = openSocket(iface, (uint8_t)node);
    if (fd < 0) {
        return 1;
    }
    if (helloPhase(fd, (uint8_t)node, &info) != 0) {
        close(fd);
        return 1;
    }
    printf("node %d: bootloader version %u, app %s, max image %u KB\n", node, (unsigned)info.blVersion,
           info.appValid ? "valid" : "not valid", (unsigned)info.maxKb);
    if (infoOnly) {
        close(fd);
        return 0;
    }
    rc = flashImage(fd, (uint8_t)node, size);
    close(fd);
    return rc == 0 ? 0 : 1;
}
