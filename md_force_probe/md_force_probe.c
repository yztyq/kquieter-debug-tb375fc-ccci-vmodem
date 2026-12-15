// SPDX-License-Identifier: GPL-2.0
/*
 * md_force_probe: 让被 bootloader 关掉的 MTK mddriver 节点重新可用
 *
 * 背景（TB375FC / MT6897，ColorOS 17 移植）：
 *   LK 因为 ro.boot.version=WiFi，会在把 DT 交给内核之前给 /soc/mddriver 打上
 *   status=<0x64697361 0x626c6564>("disabled" 的 cell 写法) 和 ref-args="md_disable"，
 *   于是内核 of_platform_populate 根本不会创建 mddriver 平台设备，
 *   ccci_md_all 即便 insmod 也没有设备可绑，最终拿不到 /dev/ttyCMIPC0。
 *
 * 本模块做两件事（不依赖任何私有符号）：
 *   1. 把 mddriver 节点的 status 属性就地改写成 "okay"（unflattened DT 在可写内存里）；
 *   2. 用 of_fwnode_handle() + platform_device_register_full() 显式注册一个
 *      name="ccci_md_all" 的平台设备，fwnode 指向该节点，
 *      这样 ccci_md_all.ko 一 insmod 就会通过 of_match("mediatek,mddriver") 绑定上来。
 *
 * 加载顺序：md_force_probe.ko -> ccci_util_lib -> ccci_auxadc -> ccmni ->
 *           ccci_md_all -> ccci_ccif -> ccci_cldma -> ccci_dpmaif -> ccci_fsm_scp
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/string.h>

static struct platform_device *md_force_pdev;

static int __init md_force_probe_init(void)
{
	struct device_node *np;
	struct property *pp;
	struct platform_device_info pdevinfo;
	int ret;

	np = of_find_node_by_name(NULL, "mddriver");
	if (!np) {
		printk(KERN_ERR "md_force: /soc/mddriver not found in DT\n");
		return -ENODEV;
	}
	printk(KERN_INFO "md_force: found node %pOF\n", np);

	pp = of_find_property(np, "status", NULL);
	if (pp && pp->value && pp->length >= 4) {
		printk(KERN_INFO "md_force: status len=%u, value=%*phN\n",
			pp->length, (int)pp->length, pp->value);
		memset(pp->value, 0, pp->length);
		strcpy((char *)pp->value, "okay");
		printk(KERN_INFO "md_force: status rewritten to okay\n");
	} else {
		printk(KERN_WARNING "md_force: no status property, skip rewrite\n");
	}

	printk(KERN_INFO "md_force: of_device_is_available=%d\n", of_device_is_available(np));

	memset(&pdevinfo, 0, sizeof(pdevinfo));
	pdevinfo.name = "ccci_md_all";
	pdevinfo.id = PLATFORM_DEVID_NONE;
	pdevinfo.fwnode = of_fwnode_handle(np);
	pdevinfo.dma_mask = DMA_BIT_MASK(32);

	md_force_pdev = platform_device_register_full(&pdevinfo);
	if (IS_ERR(md_force_pdev)) {
		ret = PTR_ERR(md_force_pdev);
		printk(KERN_ERR "md_force: register platform device failed: %d\n", ret);
		md_force_pdev = NULL;
		return ret;
	}

	/*
	 * platform_device_register_full() 只会带上 fwnode，dev->of_node 仍是 NULL；
	 * 而 platform bus 的 of_driver_match_device() 看的是 dev->of_node，
	 * 所以这里补上 of_node 再重新触发一次驱动匹配。
	 */
	md_force_pdev->dev.of_node = of_node_get(np);
	ret = device_attach(&md_force_pdev->dev);
	printk(KERN_INFO "md_force: device_attach -> %d (1=已绑定, 0=暂时无驱动)\n", ret);

	printk(KERN_INFO "md_force: platform device registered as %s\n",
		dev_name(&md_force_pdev->dev));
	return 0;
}

static void __exit md_force_probe_exit(void)
{
	if (md_force_pdev)
		platform_device_unregister(md_force_pdev);
	printk(KERN_INFO "md_force: unloaded\n");
}

module_init(md_force_probe_init);
module_exit(md_force_probe_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Re-enable bootloader-disabled MTK mddriver DT node and register its platform device");
MODULE_AUTHOR("TB375FC bring-up");
