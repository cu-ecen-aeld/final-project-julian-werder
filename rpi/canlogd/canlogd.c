/*
 * canlogd: read frames from /dev/canlog and append them to a log file on the
 * SD card, one candump-style line per frame:
 *
 *   (1731700000.123456) 0A0 [8] 01 02 03 04 05 06 07 08
 *
 *   canlogd [-d] [-f logfile] [-m maxbytes] [-p port]
 *     -d          run as a daemon (messages go to syslog)
 *     -f logfile  log file (default /root/canlog.log; /var/log is tmpfs)
 *     -m maxbytes rotate the log at this size (default 32 MiB, 0 = no limit)
 *     -p port     TCP port that streams the same lines live (default 9000, 0 = off)
 *
 * The file is flushed after every read and synced to the card at most once a
 * second, so a power cut loses about a second of frames. At maxbytes the file
 * becomes logfile.1 (replacing the old one), so the log never uses more than
 * about 2 x maxbytes of the 120 MB rootfs. SIGINT/SIGTERM stop it cleanly and
 * log the module's counters.
 *
 * TCP clients (up to 8) get every line that goes to the file, from the moment
 * they connect. The listening socket and the clients sit in the same ppoll()
 * as /dev/canlog. Client sockets are non-blocking; a client that cannot take a
 * whole line right away is disconnected, so a stalled reader never holds up the
 * log. A 9th client is accepted and closed at once. Whatever a client sends is
 * read and thrown away.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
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
#define DEFAULT_TCP_PORT 9000UL
#define MAX_CLIENTS 8
// A client may lag by about this much (the kernel doubles the value) before it counts as too slow. It
// also bounds the kernel memory a stalled client can pin on the Pi.
#define CLIENT_SNDBUF_BYTES 65536
#define LINE_MAX_BYTES 96 // longest line is about 70 bytes
#define DISCARD_BYTES 256
// 2024-01-01 00:00:00 UTC: a clock before this has not been set (no RTC, NTP not synced yet)
#define CLOCK_SET_MIN_S 1704067200LL
// ppoll() slots: the device, the listening socket, then one per client
#define SLOT_DEV 0
#define SLOT_LISTEN 1
#define SLOT_CLIENT0 2
#define SLOT_COUNT (SLOT_CLIENT0 + MAX_CLIENTS)

static volatile sig_atomic_t stopRequested = 0;
static int useSyslog = 0;
static struct pollfd pfds[SLOT_COUNT]; // fd < 0 is an unused slot, which ppoll() skips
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

// Formats one line including the newline into line (LINE_MAX_BYTES). Returns its length.
static size_t formatRecord(char *line, const struct canlog_record *rec)
{
    const int eff = (rec->can_id & CAN_EFF_FLAG_BIT) != 0;
    const unsigned len = rec->len > CANLOG_MAX_DATA ? CANLOG_MAX_DATA : rec->len;

    int n = snprintf(line, LINE_MAX_BYTES, "(%llu.%06llu) %0*X [%u]", (unsigned long long)(rec->timestamp_ns / NS_PER_SEC),
                     (unsigned long long)((rec->timestamp_ns % NS_PER_SEC) / NS_PER_US), eff ? 8 : 3,
                     rec->can_id & (eff ? CAN_EFF_MASK_BITS : CAN_SFF_MASK_BITS), len);
    size_t pos = (n > 0 && n < LINE_MAX_BYTES) ? (size_t)n : 0;
    if (rec->can_id & CAN_RTR_FLAG_BIT)
    {
        pos += (size_t)snprintf(line + pos, LINE_MAX_BYTES - pos, " remote");
    }
    else
    {
        for (unsigned i = 0; i < len; i++)
        {
            pos += (size_t)snprintf(line + pos, LINE_MAX_BYTES - pos, " %02X", rec->data[i]);
        }
    }
    // the worst case is about 70 bytes, so this only fires if the format above is ever changed
    if (pos >= LINE_MAX_BYTES - 1)
    {
        pos = LINE_MAX_BYTES - 2;
    }
    line[pos++] = '\n';
    return pos;
}

// Closes the client in this slot and frees the slot
static void dropClient(int slot, const char *why)
{
    logMsg(LOG_INFO, "canlogd: client fd %d disconnected (%s)", pfds[slot].fd, why);
    close(pfds[slot].fd);
    pfds[slot].fd = -1;
    pfds[slot].events = 0;
    pfds[slot].revents = 0;
}

// Sends one line to every client without ever waiting. A client that takes less than the whole line
// (full socket buffer: EAGAIN or a partial send) or whose connection is gone is dropped, because a
// torn line cannot be resumed and the log must not wait for a client. send() on a non-blocking socket
// does not return EINTR.
static void broadcastLine(const char *line, size_t len)
{
    for (int slot = SLOT_CLIENT0; slot < SLOT_COUNT; slot++)
    {
        if (pfds[slot].fd < 0)
        {
            continue;
        }
        ssize_t n = send(pfds[slot].fd, line, len, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n == (ssize_t)len)
        {
            continue;
        }
        if (n >= 0 || errno == EAGAIN || errno == EWOULDBLOCK)
        {
            dropClient(slot, "slow client");
        }
        else
        {
            dropClient(slot, strerror(errno));
        }
    }
}

// Opens the non-blocking listening socket on all interfaces. Returns the fd, or -1 with the reason
// already printed.
static int openListener(unsigned port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
    {
        fprintf(stderr, "canlogd: socket: %s\n", strerror(errno));
        return -1;
    }
    int one = 1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one)) < 0 ||
        bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, MAX_CLIENTS) < 0)
    {
        fprintf(stderr, "canlogd: tcp port %u: %s\n", port, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

// Takes one pending connection. With all slots busy it is closed right away. Errors that only concern
// this connection are ignored; running out of descriptors turns the listener off (the log goes on).
static void acceptClient(void)
{
    int fd = accept4(pfds[SLOT_LISTEN].fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0)
    {
        if (errno == EMFILE || errno == ENFILE || errno == ENOMEM || errno == ENOBUFS)
        {
            logMsg(LOG_ERR, "canlogd: accept: %s, no more TCP clients", strerror(errno));
            close(pfds[SLOT_LISTEN].fd);
            pfds[SLOT_LISTEN].fd = -1;
        }
        return; // EAGAIN, EINTR, ECONNABORTED and the like: the client is gone, try again later
    }
    for (int slot = SLOT_CLIENT0; slot < SLOT_COUNT; slot++)
    {
        if (pfds[slot].fd >= 0)
        {
            continue;
        }
        int sndbuf = CLIENT_SNDBUF_BYTES;
        if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) < 0)
        {
            logMsg(LOG_WARNING, "canlogd: SO_SNDBUF: %s", strerror(errno));
        }
        pfds[slot].fd = fd;
        pfds[slot].events = POLLIN;
        pfds[slot].revents = 0;
        logMsg(LOG_INFO, "canlogd: client fd %d connected", fd);
        return;
    }
    logMsg(LOG_INFO, "canlogd: too many clients (%d), closing fd %d", MAX_CLIENTS, fd);
    close(fd);
}

// Handles what ppoll() reported for one client: reads and discards anything it sent, and drops it when
// the connection errored or hung up. A client that only half-closed (recv() == 0) stays connected and
// still gets the stream; it is no longer polled for input so the end of file cannot spin the loop.
static void serviceClient(int slot)
{
    const short ev = pfds[slot].revents;
    char discard[DISCARD_BYTES];

    if (ev & (POLLERR | POLLHUP | POLLNVAL))
    {
        dropClient(slot, "connection closed");
        return;
    }
    if (ev & POLLIN)
    {
        ssize_t n = recv(pfds[slot].fd, discard, sizeof(discard), MSG_DONTWAIT);
        if (n == 0)
        {
            pfds[slot].events &= (short)~POLLIN;
        }
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
        {
            dropClient(slot, strerror(errno));
        }
    }
}

static void closeNetwork(void)
{
    for (int slot = SLOT_LISTEN; slot < SLOT_COUNT; slot++)
    {
        if (pfds[slot].fd >= 0)
        {
            close(pfds[slot].fd);
            pfds[slot].fd = -1;
        }
    }
}

// Logs one warning at start if the clock looks unset (timestamps come from CLOCK_REALTIME)
static void warnIfClockUnset(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0 && (long long)ts.tv_sec < CLOCK_SET_MIN_S)
    {
        logMsg(LOG_WARNING, "canlogd: clock not set, timestamps start at 1970 until NTP syncs");
    }
}

static void logStats(int dev, unsigned long long written)
{
    struct canlog_stats st;
    if (ioctl(dev, CANLOG_IOC_GET_STATS, &st) < 0)
    {
        logMsg(LOG_WARNING, "canlogd: stats ioctl failed: %s", strerror(errno));
        return;
    }
    logMsg(LOG_INFO, "canlogd: wrote %llu frames (module: received=%llu dropped=%llu ignored=%llu filtered=%llu)",
           written, (unsigned long long)st.received, (unsigned long long)st.dropped,
           (unsigned long long)st.ignored, (unsigned long long)st.filtered);
}

int main(int argc, char **argv)
{
    const char *logPath = DEFAULT_LOG_FILE;
    unsigned long maxBytes = DEFAULT_MAX_BYTES;
    unsigned long port = DEFAULT_TCP_PORT;
    int runDaemon = 0, opt;
    char *end;

    while ((opt = getopt(argc, argv, "df:m:p:")) != -1)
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
        case 'p':
            port = strtoul(optarg, &end, 0);
            if (*optarg == '\0' || *end != '\0' || port > UINT16_MAX)
            {
                fprintf(stderr, "canlogd: bad -p value: %s\n", optarg);
                return 2;
            }
            break;
        default: fprintf(stderr, "usage: %s [-d] [-f logfile] [-m maxbytes] [-p port]\n", argv[0]); return 2;
        }
    }
    for (int slot = 0; slot < SLOT_COUNT; slot++)
    {
        pfds[slot].fd = -1;
        pfds[slot].events = POLLIN;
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
    if (port != 0)
    {
        // a busy port must not stop the SD logging: the listener slot stays at -1 and only the file is written
        pfds[SLOT_LISTEN].fd = openListener((unsigned)port);
        if (pfds[SLOT_LISTEN].fd < 0)
        {
            fprintf(stderr, "canlogd: warning: tcp streaming is off, logging to the file only\n");
        }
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
    if (port != 0 && pfds[SLOT_LISTEN].fd >= 0)
    {
        logMsg(LOG_INFO, "canlogd: streaming on tcp port %lu (up to %d clients)", port, MAX_CLIENTS);
    }
    else if (port != 0)
    {
        logMsg(LOG_WARNING, "canlogd: tcp port %lu unavailable, logging to the file only", port);
    }
    warnIfClockUnset();

    struct canlog_record recs[READ_BATCH];
    char line[LINE_MAX_BYTES];
    pfds[SLOT_DEV].fd = dev;
    unsigned long long written = 0;
    time_t lastSync = time(NULL);
    int rc = 0;

    while (!stopRequested)
    {
        // the only place the stop signals can arrive: ppoll() returns EINTR and the loop sees the flag
        if (ppoll(pfds, SLOT_COUNT, NULL, &waitMask) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            logMsg(LOG_ERR, "canlogd: poll: %s", strerror(errno));
            rc = 1;
            break;
        }
        if (pfds[SLOT_LISTEN].fd >= 0 && (pfds[SLOT_LISTEN].revents & POLLIN))
        {
            acceptClient();
        }
        for (int slot = SLOT_CLIENT0; slot < SLOT_COUNT; slot++)
        {
            if (pfds[slot].fd >= 0 && pfds[slot].revents != 0)
            {
                serviceClient(slot);
            }
        }
        if (pfds[SLOT_DEV].revents == 0)
        {
            continue;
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
            size_t len = formatRecord(line, &recs[i]);
            // the file comes first and is never skipped; clients are best effort
            if (fwrite(line, 1, len, out) != len)
            {
                break; // the fflush() below reports the stream error
            }
            written++;
            broadcastLine(line, len);
        }
        // a full card (ENOSPC) or a card error ends here with the reason in syslog
        if (fflush(out) != 0 || ferror(out))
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
    closeNetwork();
    close(dev);
    if (useSyslog)
    {
        closelog();
    }
    return rc;
}
