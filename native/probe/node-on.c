// SPDX-License-Identifier: GPL-2.0
/*
 * Test only: switch on a device that the board description has switched off,
 * once the log reaches the computer. So a hang in its first start is not
 * silent. Write a node's path to /sys/module/node_on/parameters/path.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>

static int node_on(const char *text, const struct kernel_param *param)
{
	struct of_changeset *change;
	struct device_node *node;
	char path[128];
	int ret;

	if (strscpy(path, text, sizeof(path)) < 0)
		return -EINVAL;
	node = of_find_node_by_path(strim(path));
	if (!node)
		return -ENODEV;
	if (of_device_is_available(node)) {
		of_node_put(node);
		return -EEXIST;
	}
	/* Kept until the phone restarts, and the node with it. */
	change = kzalloc(sizeof(*change), GFP_KERNEL);
	if (!change)
		return -ENOMEM;
	of_changeset_init(change);
	ret = of_changeset_update_prop_string(change, node, "status", "okay");
	return ret ?: of_changeset_apply(change);
}

static const struct kernel_param_ops ops = { .set = node_on };
module_param_cb(path, &ops, NULL, 0200);

MODULE_DESCRIPTION("Switch on a device tree node for a test");
MODULE_LICENSE("GPL");
