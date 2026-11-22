/*
 * canlogctl: inspect and configure the canlog kernel module through /dev/canlog.
 *
 *   canlogctl stats                      print the counters
 *   canlogctl clear                      discard buffered frames, zero the counters
 *   canlogctl filter <id>:<mask> [...]   keep only frames matching any filter (hex)
 *   canlogctl filter none                keep every frame (the default)
 *   canlogctl filters                    print the current filter set
 *
 * A frame is kept if (can_id & mask) == (id & mask) for any filter, like a
 * SocketCAN filter; the EFF/RTR flags are part of can_id (0x80000000 / 0x40000000).
 * More than CANLOG_MAX_FILTERS filters are passed on to the module, which
 * rejects them with EINVAL.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "canlog.h"

#define CANLOG_DEV "/dev/canlog"
#define HEX_BASE 16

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

static int clearAll(int fd)
{
    if (ioctl(fd, CANLOG_IOC_CLEAR) < 0)
    {
        perror("CANLOG_IOC_CLEAR");
        return 1;
    }
    return 0;
}

static int printFilters(int fd)
{
    struct canlog_filters flt;
    if (ioctl(fd, CANLOG_IOC_GET_FILTERS, &flt) < 0)
    {
        perror("CANLOG_IOC_GET_FILTERS");
        return 1;
    }
    if (flt.count == 0)
    {
        printf("none\n");
        return 0;
    }
    for (uint32_t i = 0; i < flt.count && i < CANLOG_MAX_FILTERS; i++)
    {
        printf("%X:%X\n", flt.f[i].id, flt.f[i].mask);
    }
    return 0;
}

/* Parses a hex value that must fill the whole string and fit in 32 bits. */
static int parseHex(const char *s, uint32_t *out)
{
    char *end;
    errno = 0;
    unsigned long v = strtoul(s, &end, HEX_BASE);
    if (s[0] == '\0' || *end != '\0' || errno != 0 || v > UINT32_MAX)
    {
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

/* Parses "<id>:<mask>" (hex). */
static int parseFilter(const char *arg, struct canlog_filter *f)
{
    char buf[64];
    char *colon;
    if (strlen(arg) >= sizeof(buf))
    {
        return -1;
    }
    strcpy(buf, arg);
    colon = strchr(buf, ':');
    if (colon == NULL)
    {
        return -1;
    }
    *colon = '\0';
    if (parseHex(buf, &f->id) < 0 || parseHex(colon + 1, &f->mask) < 0)
    {
        return -1;
    }
    return 0;
}

static int setFilters(int fd, int argc, char **argv)
{
    struct canlog_filters flt;
    memset(&flt, 0, sizeof(flt));

    if (argc == 1 && strcmp(argv[0], "none") == 0)
    {
        flt.count = 0;
    }
    else
    {
        for (int i = 0; i < argc; i++)
        {
            /* Only the first CANLOG_MAX_FILTERS fit; count still says how many
             * were given, so the module reports EINVAL for too many.
             */
            if (i < CANLOG_MAX_FILTERS && parseFilter(argv[i], &flt.f[i]) < 0)
            {
                fprintf(stderr, "bad filter '%s', expected <id>:<mask> in hex\n", argv[i]);
                return 2;
            }
        }
        flt.count = (uint32_t)argc;
    }
    if (ioctl(fd, CANLOG_IOC_SET_FILTERS, &flt) < 0)
    {
        fprintf(stderr, "CANLOG_IOC_SET_FILTERS: %s\n", strerror(errno));
        return 1;
    }
    return 0;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "usage: %s stats | clear | filters | filter none | filter <id>:<mask> [...]\n", prog);
}

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        usage(argv[0]);
        return 2;
    }
    const char *cmd = argv[1];
    const int is_filter = strcmp(cmd, "filter") == 0;
    if (!is_filter && argc != 2)
    {
        usage(argv[0]);
        return 2;
    }
    if (is_filter && argc < 3)
    {
        usage(argv[0]);
        return 2;
    }
    if (!is_filter && strcmp(cmd, "stats") != 0 && strcmp(cmd, "clear") != 0 &&
        strcmp(cmd, "filters") != 0)
    {
        usage(argv[0]);
        return 2;
    }

    int fd = open(CANLOG_DEV, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
    {
        perror(CANLOG_DEV);
        return 1;
    }

    int rc;
    if (strcmp(cmd, "stats") == 0)
    {
        rc = printStats(fd);
    }
    else if (strcmp(cmd, "clear") == 0)
    {
        rc = clearAll(fd);
    }
    else if (strcmp(cmd, "filters") == 0)
    {
        rc = printFilters(fd);
    }
    else
    {
        rc = setFilters(fd, argc - 2, argv + 2);
    }
    close(fd);
    return rc;
}
