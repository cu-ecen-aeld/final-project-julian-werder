# make predefines CC=cc, so ?= would never pick up CROSS_COMPILE
ifdef CROSS_COMPILE
CC = $(CROSS_COMPILE)gcc
endif
CFLAGS ?= -g -Wall -Werror
LDFLAGS ?=
# canlog.h lives with the module; Buildroot passes its copy of the canlog package here
CANLOG_INC ?= ../canlog

all: canlogd canloss

canlogd: canlogd.c
	$(CC) $(CFLAGS) -I$(CANLOG_INC) -o $@ $^ $(LDFLAGS)

canloss: canloss.c
	$(CC) $(CFLAGS) -I$(CANLOG_INC) -o $@ $^ $(LDFLAGS)

# test client for test/qemu-canlogd-test.sh, not part of `all` and not installed
tcpclient: test/tcpclient.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

# sends 0x7F1 + sequence frames for the canloss --no-trigger step, same status as tcpclient
sendburst: test/sendburst.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f canlogd canloss tcpclient sendburst

.PHONY: all clean
