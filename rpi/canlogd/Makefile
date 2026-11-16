# make predefines CC=cc, so ?= would never pick up CROSS_COMPILE
ifdef CROSS_COMPILE
CC = $(CROSS_COMPILE)gcc
endif
CFLAGS ?= -g -Wall -Werror
LDFLAGS ?=

all: canlogd

canlogd: canlogd.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f canlogd

.PHONY: all clean
