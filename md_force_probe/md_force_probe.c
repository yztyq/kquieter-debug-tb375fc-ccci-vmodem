// SPDX-License-Identifier: GPL-2.0
/*
 * md_force_probe: 让被 bootloader 关掉的 MTK mddriver 节点重新可用
 *
 * v2: 所有动作都可单独开关（模块参数），便于定位崩溃点
 *   rewrite_status=1  就地改写 /soc/mddriver 的 status -> "okay"（默认开）
 *   reg_device=1      注册 name="ccci_md_all" 的 platform device（默认开）
 *   do_attach=0       注册后是否立刻 device_attach（默认关：让 ccci_md_all.ko 自己 bind）
 *
 * 用法：
 *   insmod md_force_probe.ko rewrite_status=0 reg_device=1   # 只注册设备，不碰 DT
 *   insmod md_force_probe.ko rewrite_status=1 reg_device=1   # 写 status + 注册
 *   insmod md_force_probe.ko do_attach=1                     # 再加一次手工 attach
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/string.h>
#include <linux/mm.h>
#include <linux/pm.h>

static bool rewrite_status = true;
static bool reg_device = true;
static bool do_attach = false;
static int force_id = PLATFORM_DEVID_NONE;

module_param(rewrite_status, bool, 0644);
module_param(reg_device, bool, 0644);
module_param(do_attach, bool, 0644);
module_param(force_id, int, 0644);

static int md_force_pm_runtime_suspend(struct device *dev)
{
	return 0;
}

static int md_force_pm_runtime_resume(struct device *dev)
{
	return 0;
}

/*
 * 空 PM domain：占住 dev->pm_domain，让 platform_probe() 的
 * dev_pm_domain_attach(_dev, true) 直接返回 0，不再去 power_on
 * mddriver 节点上的 md 电源域（WiFi 机型上该域上电失败会触发重启）。
 */
static struct dev_pm_domain md_force_dummy_pm = {
	.ops = {
		.runtime_suspend = md_force_pm_runtime_suspend,
		.runtime_resume = md_force_pm_runtime_resume,
	},
};

static struct platform_device *md_force_pdev;

static void dump_status(struct device_node *np)
{
	struct property *pp = of_find_property(np, "status", NULL);

	if (!pp) {
		printk(KERN_INFO "md_force: no status property\n");
		return;
	}
	printk(KERN_INFO "md_force: status prop len=%u value_ptr=%px avail=%d\n",
	       pp->length, pp->value, of_device_is_available(np));
	if (pp->value && pp->length >= 5)
		printk(KERN_INFO "md_force: status bytes = %.8s\n",
		       (char *)pp->value);
}

static int __init md_force_probe_init(void)
{
	struct device_node *np;
	struct platform_device_info pdevinfo;
	int ret;

	np = of_find_node_by_name(NULL, "mddriver");
	if (!np) {
		printk(KERN_ERR "md_force: /soc/mddriver not found in DT\n");
		return -ENODEV;
	}
	printk(KERN_INFO "md_force: params rewrite=%d reg=%d attach=%d id=%d\n",
	       rewrite_status, reg_device, do_attach, force_id);
	dump_status(np);

	if (rewrite_status) {
		struct property *pp = of_find_property(np, "status", NULL);

		if (pp && pp->value && pp->length >= 5) {
			/*
			 * 只做"同长度原地覆盖"：先把整段清 0 再写 okay，
			 * 避免 strcpy 越过 length 边界。
			 */
			memset(pp->value, 0, pp->length);
			memcpy(pp->value, "okay", 4);
			printk(KERN_INFO "md_force: status -> okay, avail now=%d\n",
			       of_device_is_available(np));
		} else {
			printk(KERN_WARNING "md_force: status missing/short, skip\n");
		}
	}

	if (reg_device) {
		memset(&pdevinfo, 0, sizeof(pdevinfo));
		pdevinfo.name = "ccci_md_all";
		pdevinfo.id = force_id;
		pdevinfo.fwnode = of_fwnode_handle(np);
		pdevinfo.dma_mask = DMA_BIT_MASK(32);

		md_force_pdev = platform_device_register_full(&pdevinfo);
		if (IS_ERR(md_force_pdev)) {
			ret = PTR_ERR(md_force_pdev);
			printk(KERN_ERR "md_force: register failed %d\n", ret);
			md_force_pdev = NULL;
			return ret;
		}
		printk(KERN_INFO "md_force: pdev %s registered (of_node=%d)\n",
		       dev_name(&md_force_pdev->dev),
		       md_force_pdev->dev.of_node != NULL);

		md_force_pdev->dev.pm_domain = &md_force_dummy_pm;
		md_force_pdev->dev.of_node = of_node_get(np);
		printk(KERN_INFO "md_force: of_node patched, awaiting ccci_md_all\n");

		if (do_attach) {
			ret = device_attach(&md_force_pdev->dev);
			printk(KERN_INFO "md_force: device_attach -> %d\n", ret);
		}
	}

	printk(KERN_INFO "md_force: init done\n");
	return 0;
}

static void __exit md_force_probe_exit(void)
{
	if (md_force_pdev) {
		platform_device_unregister(md_force_pdev);
		md_force_pdev = NULL;
	}
	printk(KERN_INFO "md_force: unloaded\n");
}

module_init(md_force_probe_init);
module_exit(md_force_probe_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Re-enable bootloader-disabled MTK mddriver DT node and register its platform device");
MODULE_AUTHOR("TB375FC bring-up");
