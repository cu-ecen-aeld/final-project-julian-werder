// SPDX-License-Identifier: GPL-2.0
/*
 * canlog: captures every classic CAN frame received on one SocketCAN
 * interface (module parameter ifname, default can0) into a fixed-size ring
 * buffer, timestamped on arrival. Userspace reads the frames, oldest first,
 * from /dev/canlog as struct canlog_record entries (canlog.h); poll() and the
 * stats/clear/filter ioctls are supported. When the ring is full the oldest
 * frame is overwritten and counted as dropped. An optional set of up to 16
 * id/mask filters limits which frames are stored; the rest are counted as
 * filtered.
 *
 * The interface may appear after the module loads, or go away while it is
 * loaded (e.g. the MCP2515 driver or vcan being removed): a netdevice notifier
 * attaches to it on register and detaches on unregister.
 */
#include <linux/can.h>
#include <linux/can/core.h>
#include <linux/can/skb.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/if_arp.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/poll.h>
#include <linux/rtnetlink.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <net/net_namespace.h>

#include "canlog.h"

#define CANLOG_NAME "canlog"
#define CANLOG_DEFAULT_RING_SIZE 1024U
#define CANLOG_MAX_RING_SIZE 65536U /* 1.5 MB of records */
/* Records moved out of the ring per lock hold in read(): bounds how long the
 * receive path waits on the lock and the stack used for the copy (384 B).
 */
#define CANLOG_READ_BATCH 16U

static char *ifname = "can0";
module_param(ifname, charp, 0444);
MODULE_PARM_DESC(ifname, "CAN interface to capture (default can0)");

static unsigned int ring_size = CANLOG_DEFAULT_RING_SIZE;
module_param(ring_size, uint, 0444);
MODULE_PARM_DESC(ring_size, "Ring buffer size in frames, 1..65536 (default 1024)");

struct canlog_ring {
	struct canlog_record *records;
	unsigned int capacity;
	unsigned int head;  /* next slot written; also the oldest record when full */
	unsigned int count; /* records waiting to be read */
	u64 received;
	u64 dropped;
	u64 ignored;
	u64 filtered;
	struct canlog_filters filters; /* count == 0: keep every frame */
	spinlock_t lock; /* receive path (softirq) vs. read/ioctl (process context) */
};

static struct canlog_ring ring;
static DECLARE_WAIT_QUEUE_HEAD(read_wq);

/* Interface being captured, NULL while waiting for it. Changed only under
 * RTNL (netdevice notifier, module exit).
 */
static struct net_device *watched_dev;
static netdevice_tracker watched_tracker;
static char canlog_ident[] = CANLOG_NAME;

static dev_t canlog_devt;
static struct cdev canlog_cdev;
static struct class *canlog_class;
static struct device *canlog_device;

/* ---- Receive path ---- */

/* True if can_id passes the filter set. Called with ring.lock held. */
static bool canlog_match(u32 can_id)
{
	unsigned int i;

	if (ring.filters.count == 0)
		return true;
	for (i = 0; i < ring.filters.count; i++) {
		const struct canlog_filter *flt = &ring.filters.f[i];

		if ((can_id & flt->mask) == (flt->id & flt->mask))
			return true;
	}
	return false;
}

/* Called by the CAN core for every frame on the watched interface, in
 * softirq context under rcu_read_lock(). The skb belongs to the caller.
 */
static void canlog_rx(struct sk_buff *skb, void *data)
{
	const u64 now_ns = ktime_get_real_ns();
	const struct can_frame *cf;
	struct canlog_record *rec;

	spin_lock_bh(&ring.lock);
	if (!can_is_can_skb(skb)) {
		ring.ignored++;
		spin_unlock_bh(&ring.lock);
		return;
	}
	cf = (const struct can_frame *)skb->data;

	if (!canlog_match(cf->can_id)) {
		ring.filtered++;
		spin_unlock_bh(&ring.lock);
		return;
	}

	if (ring.count == ring.capacity) {
		/* Full: head is the oldest record and gets overwritten. */
		ring.dropped++;
		ring.count--;
	}
	rec = &ring.records[ring.head];
	memset(rec, 0, sizeof(*rec));
	rec->timestamp_ns = now_ns;
	rec->can_id = cf->can_id;
	rec->len = cf->len;
	memcpy(rec->data, cf->data, cf->len);

	ring.head = (ring.head + 1) % ring.capacity;
	ring.count++;
	ring.received++;
	spin_unlock_bh(&ring.lock);

	wake_up_interruptible(&read_wq);
}

static bool canlog_has_data(void)
{
	bool has_data;

	spin_lock_bh(&ring.lock);
	has_data = ring.count > 0;
	spin_unlock_bh(&ring.lock);
	return has_data;
}

/* ---- Interface tracking (RTNL held) ---- */

static void canlog_attach(struct net_device *dev)
{
	/* can_id 0 with mask 0 matches every (non-error) frame. */
	int ret = can_rx_register(dev_net(dev), dev, 0, 0, canlog_rx, NULL, canlog_ident,
				  NULL);

	if (ret) {
		netdev_warn(dev, "canlog: can_rx_register failed: %d\n", ret);
		return;
	}
	netdev_hold(dev, &watched_tracker, GFP_KERNEL);
	watched_dev = dev;
	netdev_info(dev, "canlog: capturing frames\n");
}

static void canlog_detach(void)
{
	struct net_device *dev = watched_dev;

	can_rx_unregister(dev_net(dev), dev, 0, 0, canlog_rx, NULL);
	watched_dev = NULL;
	netdev_info(dev, "canlog: stopped capturing\n");
	netdev_put(dev, &watched_tracker);
}

static int canlog_netdev_event(struct notifier_block *nb, unsigned long event, void *ptr)
{
	struct net_device *dev = netdev_notifier_info_to_dev(ptr);

	if (!net_eq(dev_net(dev), &init_net) || dev->type != ARPHRD_CAN)
		return NOTIFY_DONE;

	switch (event) {
	case NETDEV_REGISTER:
		if (!watched_dev && strcmp(dev->name, ifname) == 0)
			canlog_attach(dev);
		break;
	case NETDEV_UNREGISTER:
		if (dev == watched_dev)
			canlog_detach();
		break;
	default:
		break;
	}
	return NOTIFY_DONE;
}

static struct notifier_block canlog_notifier = {
	.notifier_call = canlog_netdev_event,
};

/* ---- /dev/canlog ---- */

static int canlog_open(struct inode *inode, struct file *filp)
{
	return nonseekable_open(inode, filp);
}

/* Moves up to max records, oldest first, out of the ring into out[]. */
static unsigned int canlog_take(struct canlog_record *out, unsigned int max)
{
	unsigned int n = 0;

	spin_lock_bh(&ring.lock);
	while (n < max && ring.count > 0) {
		const unsigned int oldest =
			(ring.head + ring.capacity - ring.count) % ring.capacity;

		out[n++] = ring.records[oldest];
		ring.count--;
	}
	spin_unlock_bh(&ring.lock);
	return n;
}

static ssize_t canlog_read(struct file *filp, char __user *buf, size_t count, loff_t *ppos)
{
	struct canlog_record batch[CANLOG_READ_BATCH];
	size_t wanted = count / sizeof(struct canlog_record);
	size_t copied = 0;
	int ret;

	if (wanted == 0)
		return -EINVAL;

	for (;;) {
		while (wanted > 0) {
			const unsigned int n =
				canlog_take(batch, min_t(size_t, wanted, CANLOG_READ_BATCH));
			const size_t bytes = n * sizeof(batch[0]);

			if (n == 0)
				break;
			/* Records already taken out of the ring are lost on a fault. */
			if (copy_to_user(buf + copied, batch, bytes))
				return copied ? copied : -EFAULT;
			copied += bytes;
			wanted -= n;
		}
		if (copied > 0)
			return copied;
		/* Empty, possibly because another reader got the frames first. */
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(read_wq, canlog_has_data());
		if (ret)
			return ret;
	}
}

static __poll_t canlog_poll(struct file *filp, poll_table *wait)
{
	poll_wait(filp, &read_wq, wait);
	return canlog_has_data() ? (EPOLLIN | EPOLLRDNORM) : 0;
}

static long canlog_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct canlog_filters filters;
	struct canlog_stats stats;

	switch (cmd) {
	case CANLOG_IOC_GET_STATS:
		memset(&stats, 0, sizeof(stats));
		spin_lock_bh(&ring.lock);
		stats.received = ring.received;
		stats.dropped = ring.dropped;
		stats.ignored = ring.ignored;
		stats.filtered = ring.filtered;
		stats.buffered = ring.count;
		stats.capacity = ring.capacity;
		spin_unlock_bh(&ring.lock);
		return copy_to_user((void __user *)arg, &stats, sizeof(stats)) ? -EFAULT : 0;
	case CANLOG_IOC_CLEAR:
		spin_lock_bh(&ring.lock);
		ring.head = 0;
		ring.count = 0;
		ring.received = 0;
		ring.dropped = 0;
		ring.ignored = 0;
		ring.filtered = 0;
		spin_unlock_bh(&ring.lock);
		return 0;
	case CANLOG_IOC_SET_FILTERS:
		if (copy_from_user(&filters, (const void __user *)arg, sizeof(filters)))
			return -EFAULT;
		if (filters.count > CANLOG_MAX_FILTERS)
			return -EINVAL;
		spin_lock_bh(&ring.lock);
		ring.filters = filters;
		spin_unlock_bh(&ring.lock);
		return 0;
	case CANLOG_IOC_GET_FILTERS:
		spin_lock_bh(&ring.lock);
		filters = ring.filters;
		spin_unlock_bh(&ring.lock);
		return copy_to_user((void __user *)arg, &filters, sizeof(filters)) ? -EFAULT : 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations canlog_fops = {
	.owner = THIS_MODULE,
	.open = canlog_open,
	.read = canlog_read,
	.poll = canlog_poll,
	.unlocked_ioctl = canlog_ioctl,
	.compat_ioctl = compat_ptr_ioctl,
};

/* ---- Load / unload ---- */

static int __init canlog_init(void)
{
	bool attached;
	int ret;

	if (ring_size == 0 || ring_size > CANLOG_MAX_RING_SIZE) {
		pr_err("canlog: ring_size must be 1..%u\n", CANLOG_MAX_RING_SIZE);
		return -EINVAL;
	}
	ring.records = kvcalloc(ring_size, sizeof(*ring.records), GFP_KERNEL);
	if (!ring.records)
		return -ENOMEM;
	ring.capacity = ring_size;
	spin_lock_init(&ring.lock);

	ret = alloc_chrdev_region(&canlog_devt, 0, 1, CANLOG_NAME);
	if (ret)
		goto err_free_ring;

	cdev_init(&canlog_cdev, &canlog_fops);
	canlog_cdev.owner = THIS_MODULE;
	ret = cdev_add(&canlog_cdev, canlog_devt, 1);
	if (ret)
		goto err_unregister_region;

	/* devtmpfs creates /dev/canlog from these on every load. */
	canlog_class = class_create(CANLOG_NAME);
	if (IS_ERR(canlog_class)) {
		ret = PTR_ERR(canlog_class);
		goto err_del_cdev;
	}
	canlog_device = device_create(canlog_class, NULL, canlog_devt, NULL, CANLOG_NAME);
	if (IS_ERR(canlog_device)) {
		ret = PTR_ERR(canlog_device);
		goto err_destroy_class;
	}

	/* Replays NETDEV_REGISTER for interfaces that already exist. */
	ret = register_netdevice_notifier(&canlog_notifier);
	if (ret)
		goto err_destroy_device;

	rtnl_lock();
	attached = watched_dev;
	rtnl_unlock();
	pr_info("canlog: loaded, %u frame ring, %s %s\n", ring.capacity,
		attached ? "capturing" : "waiting for", ifname);
	return 0;

err_destroy_device:
	device_destroy(canlog_class, canlog_devt);
err_destroy_class:
	class_destroy(canlog_class);
err_del_cdev:
	cdev_del(&canlog_cdev);
err_unregister_region:
	unregister_chrdev_region(canlog_devt, 1);
err_free_ring:
	kvfree(ring.records);
	return ret;
}

static void __exit canlog_exit(void)
{
	/* Replays NETDEV_UNREGISTER, which detaches; the check below covers a
	 * kernel that doesn't replay.
	 */
	unregister_netdevice_notifier(&canlog_notifier);
	rtnl_lock();
	if (watched_dev)
		canlog_detach();
	rtnl_unlock();

	/* The receive path runs under RCU and the CAN core frees the receiver
	 * entry (which points at canlog_rx) with call_rcu(): wait for in-flight
	 * canlog_rx() calls and those frees before the ring and this module's
	 * code go away.
	 */
	synchronize_net();
	rcu_barrier();

	device_destroy(canlog_class, canlog_devt);
	class_destroy(canlog_class);
	cdev_del(&canlog_cdev);
	unregister_chrdev_region(canlog_devt, 1);
	kvfree(ring.records);
	pr_info("canlog: unloaded\n");
}

module_init(canlog_init);
module_exit(canlog_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("julian-werder");
MODULE_DESCRIPTION("CAN frame logger with a ring buffer exposed as /dev/canlog");
