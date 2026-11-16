/*
 * canlogd: read frames from /dev/canlog and append them to a log file on the
 * SD card, one candump-style line per frame:
 *
 *   (1731700000.123456) 0A0 [8] 01 02 03 04 05 06 07 08
 *
 *   canlogd [-d] [-f logfile]
 *     -d          run as a daemon (messages go to syslog)
 *     -f logfile  log file (default /root/canlog.log; /var/log is tmpfs)
 *
 * The file is flushed after every read and synced to the card at most once a
 * second, so a power cut loses about a second of frames. SIGINT/SIGTERM stop
 * it cleanly and log the module's counters.
 */
#include <errno.h>
#include <fcntl.h>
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

#include "../canlog/canlog.h"

#define CANLOG_DEV "/dev/canlog"
#define DEFAULT_LOG_FILE "/root/canlog.log"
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

// no SA_RESTART, so a blocking read returns EINTR and the loop sees the flag
static int setupSignals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = onSignal;
    if (sigaction(SIGINT, &sa, NULL) < 0 || sigaction(SIGTERM, &sa, NULL) < 0)
    {
        return -1;
    }
    return 0;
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
    int runDaemon = 0, opt;

    while ((opt = getopt(argc, argv, "df:")) != -1)
    {
        switch (opt)
        {
        case 'd': runDaemon = 1; break;
        case 'f': logPath = optarg; break;
        default: fprintf(stderr, "usage: %s [-d] [-f logfile]\n", argv[0]); return 2;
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
    unsigned long long written = 0;
    time_t lastSync = time(NULL);
    int rc = 0;

    while (!stopRequested)
    {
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
        for (size_t i = 0; i < (size_t)r / sizeof(recs[0]); i++)
        {
            writeRecord(out, &recs[i]);
            written++;
        }
        if (fflush(out) != 0)
        {
            logMsg(LOG_ERR, "canlogd: write %s: %s", logPath, strerror(errno));
            rc = 1;
            break;
        }
        time_t now = time(NULL);
        if (now - lastSync >= SYNC_INTERVAL_S)
        {
            fsync(fileno(out));
            lastSync = now;
        }
    }

    fflush(out);
    fsync(fileno(out));
    fclose(out);
    logStats(dev, written);
    close(dev);
    if (useSyslog)
    {
        closelog();
    }
    return rc;
}
