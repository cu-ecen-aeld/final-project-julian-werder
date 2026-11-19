/*
 * canlogd: read frames from /dev/canlog and append them to a log file on the
 * SD card, one candump-style line per frame:
 *
 *   (1731700000.123456) 0A0 [8] 01 02 03 04 05 06 07 08
 *
 *   canlogd [-d] [-f logfile] [-m maxbytes]
 *     -d          run as a daemon (messages go to syslog)
 *     -f logfile  log file (default /root/canlog.log; /var/log is tmpfs)
 *     -m maxbytes rotate the log at this size (default 32 MiB, 0 = no limit)
 *
 * The file is flushed after every read and synced to the card at most once a
 * second, so a power cut loses about a second of frames. At maxbytes the file
 * becomes logfile.1 (replacing the old one), so the log never uses more than
 * about 2 x maxbytes of the 120 MB rootfs. SIGINT/SIGTERM stop it cleanly and
 * log the module's counters.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include "canlog.h"

#define CANLOG_DEV "/dev/canlog"
#define DEFAULT_LOG_FILE "/root/canlog.log"
#define DEFAULT_MAX_BYTES (32UL * 1024UL * 1024UL)
#define READ_BATCH 64
#define SYNC_INTERVAL_S 1
#define NS_PER_SEC 1000000000ULL
#define NS_PER_US 1000ULL
#define CAN_EFF_FLAG_BIT 0x80000000U
#define CAN_RTR_FLAG_BIT 0x40000000U
#define CAN_EFF_MASK_BITS 0x1FFFFFFFU
#define CAN_SFF_MASK_BITS 0x7FFU

static volatile sig_atomic_t stopRequested = 0;
static int useSyslog = 0;
static sigset_t waitMask; // signal mask inside ppoll(): SIGINT/SIGTERM unblocked

static void onSignal(int sig)
{
    (void)sig;
    stopRequested = 1;
}

static void logMsg(int prio, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (useSyslog)
    {
        vsyslog(prio, fmt, ap);
    }
    else
    {
        vfprintf(stderr, fmt, ap);
        fputc('\n', stderr);
    }
    va_end(ap);
}

// SIGINT/SIGTERM stay blocked except inside ppoll(), so a signal can't arrive between the stop check
// and the wait (it would be lost and the wait would block forever on an idle bus)
static int setupSignals(void)
{
    struct sigaction sa;
    sigset_t block;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = onSignal;
    if (sigaction(SIGINT, &sa, NULL) < 0 || sigaction(SIGTERM, &sa, NULL) < 0)
    {
        return -1;
    }
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &block, &waitMask) < 0)
    {
        return -1;
    }
    sigdelset(&waitMask, SIGINT);
    sigdelset(&waitMask, SIGTERM);
    return 0;
}

// The full log becomes logPath.1 (replacing the previous one) and a new file starts
static FILE *rotateLog(FILE *out, const char *logPath)
{
    char old[PATH_MAX];

    snprintf(old, sizeof(old), "%s.1", logPath);
    if (fsync(fileno(out)) != 0)
    {
        logMsg(LOG_WARNING, "canlogd: fsync %s: %s", logPath, strerror(errno));
    }
    fclose(out);
    if (rename(logPath, old) < 0)
    {
        logMsg(LOG_WARNING, "canlogd: rename %s: %s", logPath, strerror(errno));
    }
    return fopen(logPath, "a");
}

static int daemonize(void)
{
    pid_t pid = fork();
    if (pid < 0)
    {
        return -1;
    }
    if (pid > 0)
    {
        exit(0);
    }
    if (setsid() < 0)
    {
        return -1;
    }
    if (chdir("/") < 0)
    {
        return -1;
    }
    int null = open("/dev/null", O_RDWR);
    if (null < 0)
    {
        return -1;
    }
    dup2(null, STDIN_FILENO);
    dup2(null, STDOUT_FILENO);
    dup2(null, STDERR_FILENO);
    if (null > STDERR_FILENO)
    {
        close(null);
    }
    return 0;
}

static void writeRecord(FILE *out, const struct canlog_record *rec)
{
    const int eff = (rec->can_id & CAN_EFF_FLAG_BIT) != 0;
    const unsigned len = rec->len > CANLOG_MAX_DATA ? CANLOG_MAX_DATA : rec->len;

    fprintf(out, "(%llu.%06llu) %0*X [%u]", (unsigned long long)(rec->timestamp_ns / NS_PER_SEC),
            (unsigned long long)((rec->timestamp_ns % NS_PER_SEC) / NS_PER_US), eff ? 8 : 3,
            rec->can_id & (eff ? CAN_EFF_MASK_BITS : CAN_SFF_MASK_BITS), len);
    if (rec->can_id & CAN_RTR_FLAG_BIT)
    {
        fputs(" remote", out);
    }
    else
    {
        for (unsigned i = 0; i < len; i++)
        {
            fprintf(out, " %02X", rec->data[i]);
        }
    }
    fputc('\n', out);
}

static void logStats(int dev, unsigned long long written)
{
    struct canlog_stats st;
    if (ioctl(dev, CANLOG_IOC_GET_STATS, &st) < 0)
    {
        logMsg(LOG_WARNING, "canlogd: stats ioctl failed: %s", strerror(errno));
        return;
    }
    logMsg(LOG_INFO, "canlogd: wrote %llu frames (module: received=%llu dropped=%llu ignored=%llu)", written,
           (unsigned long long)st.received, (unsigned long long)st.dropped, (unsigned long long)st.ignored);
}

int main(int argc, char **argv)
{
    const char *logPath = DEFAULT_LOG_FILE;
    unsigned long maxBytes = DEFAULT_MAX_BYTES;
    int runDaemon = 0, opt;
    char *end;

    while ((opt = getopt(argc, argv, "df:m:")) != -1)
    {
        switch (opt)
        {
        case 'd': runDaemon = 1; break;
        case 'f': logPath = optarg; break;
        case 'm':
            maxBytes = strtoul(optarg, &end, 0);
            if (*end != '\0')
            {
                fprintf(stderr, "canlogd: bad -m value: %s\n", optarg);
                return 2;
            }
            break;
        default: fprintf(stderr, "usage: %s [-d] [-f logfile] [-m maxbytes]\n", argv[0]); return 2;
        }
    }

    // open both before forking so the init script sees startup errors in the exit code
    int dev = open(CANLOG_DEV, O_RDONLY);
    if (dev < 0)
    {
        fprintf(stderr, "canlogd: %s: %s\n", CANLOG_DEV, strerror(errno));
        return 1;
    }
    FILE *out = fopen(logPath, "a");
    if (out == NULL)
    {
        fprintf(stderr, "canlogd: %s: %s\n", logPath, strerror(errno));
        close(dev);
        return 1;
    }
    if (setupSignals() < 0)
    {
        perror("canlogd: sigaction");
        return 1;
    }
    if (runDaemon)
    {
        openlog("canlogd", LOG_PID, LOG_DAEMON);
        useSyslog = 1;
        if (daemonize() < 0)
        {
            logMsg(LOG_ERR, "canlogd: daemonize failed: %s", strerror(errno));
            return 1;
        }
    }
    logMsg(LOG_INFO, "canlogd: logging %s to %s", CANLOG_DEV, logPath);

    struct canlog_record recs[READ_BATCH];
    struct pollfd pfd = {.fd = dev, .events = POLLIN};
    unsigned long long written = 0;
    time_t lastSync = time(NULL);
    int rc = 0;

    while (!stopRequested)
    {
        // the only place the stop signals can arrive: ppoll() returns EINTR and the loop sees the flag
        if (ppoll(&pfd, 1, NULL, &waitMask) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            logMsg(LOG_ERR, "canlogd: poll: %s", strerror(errno));
            rc = 1;
            break;
        }
        ssize_t r = read(dev, recs, sizeof(recs));
        if (r < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            logMsg(LOG_ERR, "canlogd: read: %s", strerror(errno));
            rc = 1;
            break;
        }
        if (r == 0)
        {
            // the driver never returns 0 while open; stop instead of spinning
            logMsg(LOG_ERR, "canlogd: %s returned end of file", CANLOG_DEV);
            rc = 1;
            break;
        }
        for (size_t i = 0; i < (size_t)r / sizeof(recs[0]); i++)
        {
            writeRecord(out, &recs[i]);
            written++;
        }
        // a full card (ENOSPC) or a card error ends here with the reason in syslog
        if (fflush(out) != 0)
        {
            logMsg(LOG_ERR, "canlogd: write %s: %s", logPath, strerror(errno));
            rc = 1;
            break;
        }
        time_t now = time(NULL);
        if (now - lastSync >= SYNC_INTERVAL_S)
        {
            if (fsync(fileno(out)) != 0)
            {
                logMsg(LOG_ERR, "canlogd: fsync %s: %s", logPath, strerror(errno));
                rc = 1;
                break;
            }
            lastSync = now;
        }
        if (maxBytes > 0 && (unsigned long)ftell(out) >= maxBytes)
        {
            out = rotateLog(out, logPath);
            if (out == NULL)
            {
                logMsg(LOG_ERR, "canlogd: reopen %s: %s", logPath, strerror(errno));
                rc = 1;
                break;
            }
        }
    }

    if (out != NULL)
    {
        fflush(out);
        if (fsync(fileno(out)) != 0)
        {
            logMsg(LOG_WARNING, "canlogd: fsync %s: %s", logPath, strerror(errno));
        }
        fclose(out);
    }
    logStats(dev, written);
    close(dev);
    if (useSyslog)
    {
        closelog();
    }
    return rc;
}
