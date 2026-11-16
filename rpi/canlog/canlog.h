/* SPDX-License-Identifier: GPL-2.0 */
/*
 * canlog: interface between the canlog kernel module and its readers
 * (canlogd). Shared by both, so only fixed-size types.
 *
 * Reading /dev/canlog returns whole struct canlog_record entries, oldest
 * first. A read blocks until at least one frame is buffered (unless the file
 * is O_NONBLOCK, then -EAGAIN) and returns as many whole records as fit in
 * the read size; a read smaller than one record fails with -EINVAL.
 */
#ifndef CANLOG_H
#define CANLOG_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <linux/types.h>
#include <sys/ioctl.h>
#endif

#define CANLOG_MAX_DATA 8 /* classic CAN payload */

/* One captured frame, 24 bytes. */
struct canlog_record {
	__u64 timestamp_ns; /* CLOCK_REALTIME when the frame reached canlog */
	__u32 can_id;       /* as in struct can_frame: id + CAN_EFF/RTR/ERR_FLAG */
	__u8 len;           /* payload bytes, 0..CANLOG_MAX_DATA */
	__u8 reserved[3];
	__u8 data[CANLOG_MAX_DATA];
};

struct canlog_stats {
	__u64 received; /* frames stored since load (or since CANLOG_IOC_CLEAR) */
	__u64 dropped;  /* oldest frames overwritten because the ring was full */
	__u64 ignored;  /* non-classic frames (CAN FD/XL) skipped */
	__u32 buffered; /* frames waiting to be read */
	__u32 capacity; /* ring size in frames (module parameter ring_size) */
};

#define CANLOG_IOC_MAGIC 'k'
/* Copy the counters to userspace. */
#define CANLOG_IOC_GET_STATS _IOR(CANLOG_IOC_MAGIC, 1, struct canlog_stats)
/* Discard buffered frames and zero the counters. */
#define CANLOG_IOC_CLEAR _IO(CANLOG_IOC_MAGIC, 2)

#endif /* CANLOG_H */
