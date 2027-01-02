// SPDX-License-Identifier: GPL-2.0
/* A stand-in for the audio DSP and the PMIC's codec registers, to run the real
 * sound drivers in an emulator. It answers every APR command with success,
 * plays and records in real time, and prints what a DSP would have been told. */
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/irqdomain.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/rpmsg.h>
#include <linux/sizes.h>
#include <linux/slab.h>
#include <linux/soc/qcom/apr.h>
#include <linux/workqueue.h>
#include "rpmsg_internal.h"

static struct rpmsg_device *channel;
static struct rpmsg_endpoint *endpoint;
static bool mute; /* stop answering, like a DSP that crashed */
module_param(mute, bool, 0644);
static uint version = 0x40000;
module_param(version, uint, 0644);

/* ---- answers ---- */
struct answer {
	struct delayed_work work;
	int len;
	struct { struct apr_hdr hdr; u32 data[16]; } __packed pkt;
};
static struct workqueue_struct *queue;
static ktime_t busy[16][2];

static void deliver(struct work_struct *work)
{
	struct answer *a = container_of(work, struct answer, work.work);

	if (endpoint)
		endpoint->cb(channel, &a->pkt, a->len, endpoint->priv, 0);
	kfree(a);
}

static void answer(const struct apr_hdr *cmd, u32 opcode, const u32 *data, int words, unsigned long delay)
{
	struct answer *a = kzalloc(sizeof(*a), GFP_ATOMIC);

	a->len = APR_HDR_SIZE + words * 4;
	a->pkt.hdr = (struct apr_hdr){
		.hdr_field = APR_HDR_FIELD(APR_MSG_TYPE_CMD_RSP, APR_HDR_LEN(APR_HDR_SIZE), APR_PKT_VER),
		.pkt_size = a->len,
		.src_svc = cmd->dest_svc, .src_domain = cmd->dest_domain, .src_port = cmd->dest_port,
		.dest_svc = cmd->src_svc, .dest_domain = cmd->src_domain, .dest_port = cmd->src_port,
		.token = cmd->token, .opcode = opcode,
	};
	if (cmd->dest_svc >= 9 && !cmd->dest_port) /* a new voice session gets a handle */
		a->pkt.hdr.src_port = 0x100 * cmd->dest_svc + 1;
	memcpy(a->pkt.data, data, words * 4);
	INIT_DELAYED_WORK(&a->work, deliver);
	queue_delayed_work(queue, &a->work, delay);
}

/* ---- what was played ---- */
static const struct reserved_mem *region; /* where the phone's sound buffers are */
static u8 *buffers;
#define RING (48000 * 4 * 2)
static u8 *ring;
static size_t written;

static void play(u32 phys, u32 size)
{
	const u8 *from = buffers + (phys - region->base);

	while (size--) {
		ring[written % RING] = *from++;
		written++;
	}
}

/* Gives the last second as it was sent to the speaker. */
static ssize_t ring_read(struct file *f, char __user *to, size_t n, loff_t *at)
{
	static u8 chunk[4096];
	size_t start = written > RING / 2 ? written - RING / 2 : 0, done = 0;

	if (f->private_data != ring) {
		f->private_data = ring;
		*at = start;
	}
	while (done < n && *at < start + RING / 2) {
		size_t i, part = min3(n - done, sizeof(chunk), (size_t)(start + RING / 2 - *at));

		for (i = 0; i < part; i++)
			chunk[i] = ring[((size_t)*at + i) % RING];
		if (copy_to_user(to + done, chunk, part))
			return -EFAULT;
		*at += part;
		done += part;
	}
	return done;
}
static const struct file_operations ring_fops = { .owner = THIS_MODULE, .read = ring_read };
static struct miscdevice ring_dev = { .minor = MISC_DYNAMIC_MINOR, .name = "played", .fops = &ring_fops };

static unsigned long pace(int session, int dir, u32 bytes)
{
	ktime_t now = ktime_get(), *b = &busy[session & 15][dir];

	*b = ktime_add_us(ktime_after(*b, now) ? *b : now, div_u64(bytes / 4 * 1000000ULL, 48000));
	return usecs_to_jiffies((u32)ktime_to_us(ktime_sub(*b, now)));
}

static int dsp_send(struct rpmsg_endpoint *ept, void *data, int len)
{
	const struct apr_hdr *h = data;
	const u32 *p = data + APR_HDR_SIZE;
	int words = (len - APR_HDR_SIZE) / 4;
	u32 r[8] = { h->opcode, 0 };
	static const char *const names[] = { [3] = "core", [4] = "afe", [7] = "asm", [8] = "adm", [9] = "mvm", [10] = "cvs", [11] = "cvp" };

	if (h->opcode != 0x10dab && h->opcode != 0x10dac) {
		char line[200];
		int i, n = 0;

		line[0] = 0;
		for (i = 0; i < words && i < 16; i++)
			n += scnprintf(line + n, sizeof(line) - n, " %x", p[i]);
		pr_info("dsp: %s %x%s\n", h->dest_svc < 12 && names[h->dest_svc] ? names[h->dest_svc] : "?", h->opcode, line);
	}
	if (mute)
		return 0;

	switch (h->opcode) {
	case 0x12905: { /* service versions */
		u32 v[] = { 0, 3, 3, version, 4, 0x20000, 7, 0x20000 };

		answer(h, 0x12906, v, 8, 0);
		return 0;
	}
	case 0x1292c: /* framework version: too new for this DSP */
		r[1] = 7;
		break;
	case 0x1290c:
		r[0] = 1;
		answer(h, 0x1290d, r, 1, 0);
		return 0;
	case 0x10326: /* ADM open */
		r[0] = 0;
		r[1] = 1;
		answer(h, 0x10329, r, 2, 0);
		return 0;
	case 0x10d92: /* ASM map */
		r[0] = 0x77;
		answer(h, 0x10d93, r, 1, 0);
		return 0;
	case 0x10dab: /* write */
		play(p[0], p[3]);
		r[0] = p[0]; r[1] = p[1]; r[2] = p[2];
		answer(h, 0x10d99, r, 4, pace(h->src_port >> 8, 0, p[3]));
		return 0;
	case 0x10dac: { /* read: a 1 kHz square wave in the left half */
		s16 *to = (s16 *)(buffers + (p[0] - region->base));
		u32 i;

		for (i = 0; i < p[3] / 4; i++) {
			to[2 * i] = i % 48 < 24 ? 8000 : -8000;
			to[2 * i + 1] = 0;
		}
		r[0] = 0; r[1] = p[0]; r[2] = p[1];
		answer(h, 0x10d9a, r, 8, pace(h->src_port >> 8, 1, p[3]));
		return 0;
	}
	case 0x10bdb: /* end of stream */
		answer(h, 0x10c1c, r, 2, pace(h->src_port >> 8, 0, 0));
		return 0;
	}
	answer(h, APR_BASIC_RSP_RESULT, r, 2, 0);
	return 0;
}

static void ept_destroy(struct rpmsg_endpoint *ept) { endpoint = NULL; }
static const struct rpmsg_endpoint_ops ept_ops = { .destroy_ept = ept_destroy, .send = dsp_send, .trysend = dsp_send };

static struct rpmsg_endpoint *ept_create(struct rpmsg_device *rpdev, rpmsg_rx_cb_t cb, void *priv, struct rpmsg_channel_info info)
{
	struct rpmsg_endpoint *ept = kzalloc(sizeof(*ept), GFP_KERNEL);

	kref_init(&ept->refcount);
	mutex_init(&ept->cb_lock);
	ept->rpdev = rpdev;
	ept->cb = cb;
	ept->priv = priv;
	ept->ops = &ept_ops;
	endpoint = ept;
	return ept;
}
static const struct rpmsg_device_ops dev_ops = { .create_ept = ept_create };

static struct device *parent;
static void channel_free(struct device *dev) { kfree(to_rpmsg_device(dev)); }
static int channel_start(void)
{
	channel = kzalloc(sizeof(*channel), GFP_KERNEL);
	channel->ops = &dev_ops;
	strscpy(channel->id.name, "apr_audio_svc");
	channel->src = channel->dst = RPMSG_ADDR_ANY;
	channel->dev.parent = parent;
	channel->dev.of_node = of_get_child_by_name(parent->of_node, "apr");
	channel->dev.release = channel_free;
	return rpmsg_register_device(channel);
}
/* "1" starts the DSP, "0" is what happens when the modem stops. */
static int running_set(const char *val, const struct kernel_param *kp)
{
	bool on = val[0] == '1';

	if (!parent || on == !!channel)
		return 0;
	if (on)
		return channel_start();
	rpmsg_unregister_device(channel->dev.parent, &(struct rpmsg_channel_info){ .name = "apr_audio_svc", .src = RPMSG_ADDR_ANY, .dst = RPMSG_ADDR_ANY });
	channel = NULL;
	return 0;
}
static const struct kernel_param_ops running_ops = { .set = running_set };
module_param_cb(running, &running_ops, NULL, 0200);

static int dsp_probe(struct platform_device *pdev)
{
	dma_addr_t at;
	unsigned int n;

	parent = &pdev->dev;
	queue = alloc_ordered_workqueue("fake-dsp", 0);
	ring = kvzalloc(RING, GFP_KERNEL);
	/* A phone with a web page open has no large pieces of memory left for sound. */
	for (n = 0; dma_alloc_coherent(parent, SZ_128K, &at, GFP_KERNEL | __GFP_NOWARN); n++)
		;
	pr_info("fake-dsp: took %u KiB of the memory for devices\n", n * 128);
	region = of_reserved_mem_lookup(of_find_compatible_node(NULL, NULL, "shared-dma-pool"));
	buffers = region ? memremap(region->base, region->size, MEMREMAP_WC) : NULL;
	if (!buffers)
		return -ENODEV;
	return misc_register(&ring_dev);
}
static const struct of_device_id dsp_match[] = { { .compatible = "test,dsp" }, {} };
static struct platform_driver dsp_driver = { .probe = dsp_probe, .driver = { .name = "fake-dsp", .of_match_table = dsp_match } };

/* ---- PMIC ---- */
static u8 regs[0x10000];
static struct irq_domain *domain;
static int reg_read(void *c, unsigned int r, unsigned int *v) { *v = regs[r]; return 0; }
static int reg_write(void *c, unsigned int r, unsigned int v) { regs[r] = v; return 0; }
static const struct regmap_config map = { .reg_bits = 16, .val_bits = 8, .max_register = 0xffff, .reg_read = reg_read, .reg_write = reg_write };

static int irq_map(struct irq_domain *d, unsigned int virq, irq_hw_number_t hw)
{
	irq_set_chip_and_handler(virq, &dummy_irq_chip, handle_simple_irq);
	return 0;
}
static int irq_xlate(struct irq_domain *d, struct device_node *n, const u32 *spec, unsigned int cells, unsigned long *hw, unsigned int *type)
{
	*hw = (spec[1] - 0xf0) * 8 + spec[2];
	*type = IRQ_TYPE_NONE;
	return 0;
}
static const struct irq_domain_ops irq_ops = { .map = irq_map, .xlate = irq_xlate };
static int irq_set(const char *val, const struct kernel_param *kp)
{
	int n;

	return kstrtoint(val, 0, &n) ?: generic_handle_domain_irq_safe(domain, n);
}
static const struct kernel_param_ops irq_param = { .set = irq_set };
module_param_cb(irq, &irq_param, NULL, 0200);
static uint reg;
module_param(reg, uint, 0644);
static int value_get(char *buf, const struct kernel_param *kp)
{
	void __iomem *io = reg > 0xffff ? ioremap(reg, 4) : NULL; /* the digital codec's, which are in memory */
	u32 v = io ? readl(io) : regs[reg & 0xffff];

	if (io)
		iounmap(io);
	return sprintf(buf, "%x\n", v);
}
static int value_set(const char *val, const struct kernel_param *kp) { return kstrtou8(val, 0, &regs[reg & 0xffff]); }
static const struct kernel_param_ops value_ops = { .get = value_get, .set = value_set };
module_param_cb(value, &value_ops, NULL, 0644);

static int pmic_probe(struct platform_device *pdev)
{
	struct regmap *m = devm_regmap_init(&pdev->dev, NULL, NULL, &map);

	if (IS_ERR(m))
		return PTR_ERR(m);
	regs[0xf004] = 0x23; regs[0xf005] = 0x02; /* PM8909: "Conga" */
	regs[0xf104] = 0x23; regs[0xf105] = 0x09;
	domain = irq_domain_create_linear(of_fwnode_handle(pdev->dev.of_node), 32, &irq_ops, NULL);
	return of_platform_populate(pdev->dev.of_node, NULL, NULL, &pdev->dev);
}
static const struct of_device_id pmic_match[] = { { .compatible = "test,pmic" }, {} };
static struct platform_driver pmic_driver = { .probe = pmic_probe, .driver = { .name = "fake-pmic", .of_match_table = pmic_match } };

static int __init fake_init(void) { return platform_driver_register(&pmic_driver) ?: platform_driver_register(&dsp_driver); }
module_init(fake_init);
MODULE_DESCRIPTION("Stand-in for the audio DSP");
MODULE_LICENSE("GPL");
