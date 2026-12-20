/*
 * xt_quota2 - enhanced xt_quota that can count upwards and in packets
 * as a minimal accounting match.
 * by Jan Engelhardt <jengelh@medozas.de>, 2008
 *
 * Originally based on xt_quota.c:
 * 	netfilter module to enforce network quotas
 * 	Sam Johnston <samj@samj.net>
 *
 *	This program is free software; you can redistribute it and/or modify
 *	it under the terms of the GNU General Public License; either
 *	version 2 of the License, as published by the Free Software Foundation.
 */
/* Android revision 3 ABI for the RMX3371 Linux 7.2 build. */
#include <linux/module.h>
#include <linux/netfilter/x_tables.h>
#include <linux/proc_fs.h>
#include <linux/refcount.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <net/netlink.h>
#include <net/net_namespace.h>

enum {
	XT_QUOTA_INVERT = BIT(0),
	XT_QUOTA_GROW = BIT(1),
	XT_QUOTA_PACKET = BIT(2),
	XT_QUOTA_NO_CHANGE = BIT(3),
	XT_QUOTA_MASK = 15,
};

struct xt_quota_mtinfo2 {
	char name[15];
	u8 flags;
	__aligned_u64 quota;
	struct xt_quota_counter *master __aligned(8);
};
static_assert(offsetof(struct xt_quota_mtinfo2, quota) == 16);
static_assert(offsetof(struct xt_quota_mtinfo2, master) == 24);
static_assert(sizeof(struct xt_quota_mtinfo2) == 32);

struct xt_quota_counter {
	spinlock_t lock;
	u64 quota;
	struct list_head list;
	refcount_t refs;
	char name[sizeof_field(struct xt_quota_mtinfo2, name)];
	struct proc_dir_entry *entry;
};

static LIST_HEAD(counters);
static DEFINE_MUTEX(counters_mutex);
static struct proc_dir_entry *quota_dir;
static struct sock *quota_sock;

/* netd's NETLINK_NFLOG group 1 listener expects the old ULOG layout. */
struct quota_msg {
	unsigned long mark;
	long timestamp_sec, timestamp_usec;
	unsigned int hook;
	char indev_name[IFNAMSIZ], outdev_name[IFNAMSIZ];
	size_t data_len;
	char prefix[32];
	unsigned char mac_len, mac[80];
};

static void quota_alert(const struct xt_action_param *par, const char *name)
{
	struct sk_buff *msg;
	struct nlmsghdr *nlh;
	struct quota_msg *data;

	msg = nlmsg_new(sizeof(*data), GFP_ATOMIC);
	if (!msg)
		return;
	nlh = nlmsg_put(msg, 0, 0, 112, sizeof(*data), 0);
	if (!nlh) {
		kfree_skb(msg);
		return;
	}
	data = nlmsg_data(nlh);
	memset(data, 0, sizeof(*data));
	data->hook = xt_hooknum(par);
	strscpy(data->prefix, name);
	if (xt_in(par))
		strscpy(data->indev_name, xt_in(par)->name);
	if (xt_out(par))
		strscpy(data->outdev_name, xt_out(par)->name);
	nlmsg_multicast(quota_sock, msg, 0, 1, GFP_ATOMIC);
}

static ssize_t quota_read(struct file *file, char __user *buf,
			  size_t len, loff_t *ppos)
{
	struct xt_quota_counter *counter = pde_data(file_inode(file));
	char text[24];
	u64 value;
	int size;

	spin_lock_bh(&counter->lock);
	value = counter->quota;
	spin_unlock_bh(&counter->lock);
	size = scnprintf(text, sizeof(text), "%llu\n", value);
	return simple_read_from_buffer(buf, len, ppos, text, size);
}

static ssize_t quota_write(struct file *file, const char __user *buf,
			   size_t len, loff_t *ppos)
{
	struct xt_quota_counter *counter = pde_data(file_inode(file));
	u64 value;
	int ret;

	if (!len || len > 21)
		return -EINVAL;
	ret = kstrtou64_from_user(buf, len, 10, &value);
	if (ret)
		return ret;
	spin_lock_bh(&counter->lock);
	counter->quota = value;
	spin_unlock_bh(&counter->lock);
	return len;
}

static const struct proc_ops quota_ops = {
	.proc_read = quota_read,
	.proc_write = quota_write,
	.proc_lseek = default_llseek,
};

static int quota_check(const struct xt_mtchk_param *par)
{
	struct xt_quota_mtinfo2 *q = par->matchinfo;
	struct xt_quota_counter *counter;
	int ret;

	/* Android's netd owns the counters in the initial network namespace. */
	if (!net_eq(par->net, &init_net))
		return -EOPNOTSUPP;
	if (q->flags & ~XT_QUOTA_MASK)
		return -EINVAL;
	if (q->name[0]) {
		ret = xt_check_proc_name(q->name, sizeof(q->name));
		if (ret)
			return ret;
		if (q->name[0] == '.')
			return -EINVAL;
	}

	/* Serialize publication with last-user removal across IPv4 and IPv6. */
	guard(mutex)(&counters_mutex);
	if (q->name[0]) {
		list_for_each_entry(counter, &counters, list) {
			if (!strcmp(counter->name, q->name)) {
				refcount_inc(&counter->refs);
				q->master = counter;
				return 0;
			}
		}
	}
	counter = kzalloc_obj(*counter);
	if (!counter)
		return -ENOMEM;
	counter->quota = q->quota;
	spin_lock_init(&counter->lock);
	refcount_set(&counter->refs, 1);
	if (q->name[0]) {
		strscpy(counter->name, q->name);
		counter->entry = proc_create_data(counter->name, 0644, quota_dir,
						  &quota_ops, counter);
		if (!counter->entry) {
			kfree(counter);
			return -ENOMEM;
		}
		list_add(&counter->list, &counters);
	}
	q->master = counter;
	return 0;
}

static void quota_destroy(const struct xt_mtdtor_param *par)
{
	const struct xt_quota_mtinfo2 *q = par->matchinfo;
	struct xt_quota_counter *counter = q->master;

	guard(mutex)(&counters_mutex);
	if (!refcount_dec_and_test(&counter->refs))
		return;
	if (counter->entry) {
		list_del(&counter->list);
		proc_remove(counter->entry);
	}
	kfree(counter);
}

/* The Android match rejects the packet that would exhaust the quota. */
static bool quota_charge(u64 *quota, u8 flags, u32 bytes, bool *alert)
{
	u64 charge = flags & XT_QUOTA_PACKET ? 1 : bytes;
	bool change = !(flags & XT_QUOTA_NO_CHANGE);
	bool invert = flags & XT_QUOTA_INVERT;

	*alert = false;
	if (flags & XT_QUOTA_GROW) {
		if (change)
			*quota += charge;
		return true;
	}
	if (*quota > charge) {
		if (change)
			*quota -= charge;
		return !invert;
	}
	if (*quota && change) {
		*quota = 0;
		*alert = true;
	}
	return invert;
}

static bool quota_match(const struct sk_buff *skb, struct xt_action_param *par)
{
	const struct xt_quota_mtinfo2 *q = par->matchinfo;
	struct xt_quota_counter *counter = q->master;
	bool hit, alert;

	spin_lock_bh(&counter->lock);
	hit = quota_charge(&counter->quota, q->flags, skb->len, &alert);
	spin_unlock_bh(&counter->lock);
	if (alert && counter->name[0])
		quota_alert(par, counter->name);
	return hit;
}

#define QUOTA_MATCH(fam) {						\
	.name = "quota2", .family = fam, .revision = 3,			\
	.match = quota_match, .checkentry = quota_check,			\
	.destroy = quota_destroy, .me = THIS_MODULE,			\
	.matchsize = sizeof(struct xt_quota_mtinfo2),			\
	.usersize = offsetof(struct xt_quota_mtinfo2, master),		\
}

static struct xt_match quota_matches[] __read_mostly = {
	QUOTA_MATCH(NFPROTO_IPV4),
	QUOTA_MATCH(NFPROTO_IPV6),
};

static int __init quota_init(void)
{
	struct netlink_kernel_cfg cfg = { .groups = 1 };
	int ret;

	quota_dir = proc_mkdir("xt_quota", init_net.proc_net);
	if (!quota_dir)
		return -ENOMEM;
	quota_sock = netlink_kernel_create(&init_net, NETLINK_NFLOG, &cfg);
	if (!quota_sock) {
		proc_remove(quota_dir);
		return -ENOMEM;
	}
	ret = xt_register_matches(quota_matches, ARRAY_SIZE(quota_matches));
	if (ret) {
		netlink_kernel_release(quota_sock);
		proc_remove(quota_dir);
	}
	return ret;
}

static void __exit quota_exit(void)
{
	xt_unregister_matches(quota_matches, ARRAY_SIZE(quota_matches));
	netlink_kernel_release(quota_sock);
	proc_remove(quota_dir);
}

module_init(quota_init);
module_exit(quota_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Android named IPv4 and IPv6 quotas");
MODULE_ALIAS("ipt_quota2");
MODULE_ALIAS("ip6t_quota2");
