# make predefines CC=cc, so ?= would never pick up CROSS_COMPILE
ifdef CROSS_COMPILE
CC = $(CROSS_COMPILE)gcc
endif
CFLAGS ?= -g -Wall -Werror
LDFLAGS ?=
# canlog.h lives with the module; Buildroot passes its copy of the canlog package here
CANLOG_INC ?= ../canlog

all: canlogd

canlogd: canlogd.c
	$(CC) $(CFLAGS) -I$(CANLOG_INC) -o $@ $^ $(LDFLAGS)

clean:
	rm -f canlogd

.PHONY: all clean
