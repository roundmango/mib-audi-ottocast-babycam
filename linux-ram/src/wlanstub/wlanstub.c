// Stand-in for Allwinner's sunxi-wlan platform driver: bus index + PE8 power pin only.
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
static void __iomem *pe;
void sunxi_wlan_set_power(int on)
{
	u32 v = readl(pe + 0x4);
	writel((v & ~0xf) | 1, pe + 0x4);
	v = readl(pe + 0x10);
	writel(on ? v | BIT(8) : v & ~BIT(8), pe + 0x10);
	msleep(on ? 100 : 50);
	pr_info("wlanstub: power %d\n", on);
}
EXPORT_SYMBOL(sunxi_wlan_set_power);
int sunxi_wlan_get_bus_index(void) { return 1; }
EXPORT_SYMBOL(sunxi_wlan_get_bus_index);
int sunxi_wlan_get_oob_irq(int *irq_flags, int *wakeup_enable) { *irq_flags = 0; *wakeup_enable = 0; return 0; }	/* OOB irq unused (CONFIG_OOB=n) */
EXPORT_SYMBOL(sunxi_wlan_get_oob_irq);
/* The real function lives in the vendor SID driver (not built): 16-byte chip id at SID + 0x200 */
int sunxi_get_soc_chipid(u8 *id)
{
	void __iomem *sid = ioremap(0x03006200, 0x10);
	int i;
	if (!sid)
		return -ENOMEM;
	for (i = 0; i < 4; i++)
		((u32 *)id)[i] = readl(sid + 4 * i);
	iounmap(sid);
	return 0;
}
EXPORT_SYMBOL(sunxi_get_soc_chipid);
static int __init si(void) { pe = ioremap(0x020000c0, 0x30); return pe ? 0 : -ENOMEM; }
static void __exit so(void) { iounmap(pe); }
module_init(si); module_exit(so);
MODULE_LICENSE("GPL");
