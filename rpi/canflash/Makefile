# make predefines CC=cc, so ?= would never pick up CROSS_COMPILE
ifdef CROSS_COMPILE
CC = $(CROSS_COMPILE)gcc
endif
CFLAGS ?= -g -std=c11 -Wall -Wextra -Werror
LDFLAGS ?=
# in-tree: ../../common/blproto; in the Buildroot build dir: blproto/ (copied by CANFLASH_POST_RSYNC_HOOKS)
BLPROTO_DIR ?= $(if $(wildcard blproto/blproto.h),blproto,../../common/blproto)

all: canflash

canflash: canflash.c $(BLPROTO_DIR)/blproto.c
	$(CC) $(CFLAGS) -I$(BLPROTO_DIR) -o $@ $^ $(LDFLAGS)

# fake bootloader node for test/qemu-canflash-test.sh, not part of `all` and not installed
fakenode: test/fakenode.c $(BLPROTO_DIR)/blproto.c $(BLPROTO_DIR)/bl_core.c
	$(CC) $(CFLAGS) -I$(BLPROTO_DIR) -o $@ $^ $(LDFLAGS)

clean:
	rm -f canflash fakenode

.PHONY: all clean
