/*
 * tcpclient: stand-in for `nc host port > file` on a rootfs whose BusyBox has no nc,
 * and a way to build a reader that stalls.
 *
 *   tcpclient [-r rcvbuf] [-w wait_s] [-t run_s] <port> <outfile>
 *     -r rcvbuf  SO_RCVBUF in bytes, set before connect() (small = the TCP window closes early)
 *     -w wait_s  after connecting, do not read for this many seconds (default 0)
 *     -t run_s   stop reading after this many seconds in total (default 5)
 *
 * Connects to 127.0.0.1:<port> and writes everything it receives to <outfile>. Prints
 * "connected", then "bytes=<n> eof=<0|1>" when done: eof=1 means the server closed the
 * connection, eof=0 means the time ran out with the connection still open.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_RUN_S 5
#define MS_PER_S 1000
#define READ_BYTES 4096

static long long nowMs(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0)
    {
        return 0;
    }
    return (long long)ts.tv_sec * MS_PER_S + ts.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
    int rcvbuf = 0;
    long waitS = 0, runS = DEFAULT_RUN_S;
    int opt;

    while ((opt = getopt(argc, argv, "r:w:t:")) != -1)
    {
        switch (opt)
        {
        case 'r': rcvbuf = atoi(optarg); break;
        case 'w': waitS = atol(optarg); break;
        case 't': runS = atol(optarg); break;
        default: fprintf(stderr, "usage: %s [-r rcvbuf] [-w wait_s] [-t run_s] <port> <outfile>\n", argv[0]); return 2;
        }
    }
    if (argc - optind != 2)
    {
        fprintf(stderr, "usage: %s [-r rcvbuf] [-w wait_s] [-t run_s] <port> <outfile>\n", argv[0]);
        return 2;
    }
    const unsigned long port = strtoul(argv[optind], NULL, 0);
    FILE *out = fopen(argv[optind + 1], "w");
    if (out == NULL || port == 0 || port > UINT16_MAX)
    {
        fprintf(stderr, "tcpclient: bad port or outfile\n");
        return 2;
    }

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
    {
        perror("socket");
        return 1;
    }
    if (rcvbuf > 0 && setsockopt(s, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) < 0)
    {
        perror("SO_RCVBUF");
        return 1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror("connect");
        return 1;
    }
    printf("connected\n");
    fflush(stdout);

    const long long start = nowMs();
    const long long stop = start + runS * MS_PER_S;
    const long long readFrom = start + waitS * MS_PER_S;
    unsigned long long bytes = 0;
    int eof = 0;
    char buf[READ_BYTES];

    while (!eof)
    {
        const long long now = nowMs();
        if (now >= stop)
        {
            break;
        }
        const long long until = now < readFrom ? readFrom : stop;
        if (now < readFrom)
        {
            // not reading yet: a stalled reader. Sleep without touching the socket.
            struct timespec nap = {.tv_sec = (until - now) / MS_PER_S, .tv_nsec = ((until - now) % MS_PER_S) * 1000000};
            nanosleep(&nap, NULL);
            continue;
        }
        struct pollfd pfd = {.fd = s, .events = POLLIN};
        int pr = poll(&pfd, 1, (int)(stop - now));
        if (pr < 0 && errno != EINTR)
        {
            perror("poll");
            return 1;
        }
        if (pr > 0)
        {
            ssize_t n = read(s, buf, sizeof(buf));
            if (n > 0)
            {
                if (fwrite(buf, 1, (size_t)n, out) != (size_t)n)
                {
                    perror("fwrite");
                    return 1;
                }
                bytes += (unsigned long long)n;
            }
            else if (n == 0 || (errno != EINTR && errno != EAGAIN))
            {
                eof = 1; // 0 is the server closing; a reset also ends the stream
            }
        }
    }
    if (fclose(out) != 0)
    {
        perror("fclose");
        return 1;
    }
    close(s);
    printf("bytes=%llu eof=%d\n", bytes, eof);
    return 0;
}
