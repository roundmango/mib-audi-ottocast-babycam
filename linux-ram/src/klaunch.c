/* Jump from FEL to a zImage already in DRAM. zImage @0x42000000, dtb @0x44000000.
 * Arms the 16 s watchdog first so a hung kernel resets instead of losing RAM on an unplug. */
#include <stdint.h>
int main(void)
{
	volatile uint32_t *wdt = (volatile uint32_t *)0x020500a0;
	if (*(volatile uint32_t *)0x42000024 != 0x016f2818) return -1;	/* zImage magic */
	if (*(volatile uint32_t *)0x44000000 != 0xedfe0dd0) return -2;	/* dtb magic */
	asm volatile("cpsid if");
	wdt[0x14 / 4] = 0x16aa0001;	/* whole-system reset */
	wdt[0x18 / 4] = 0x16aa00b1;	/* 16 s, enable */
	wdt[0x10 / 4] = (0xa57 << 1) | 1;
	asm volatile("mcr p15, 0, %0, c14, c0, 0" ::"r"(24000000));
	asm volatile("mrc p15, 0, r3, c1, c0, 1\n orr r3, r3, #0x40\n mcr p15, 0, r3, c1, c0, 1" ::: "r3");
	asm volatile("mrc p15, 0, r3, c1, c0, 0\n bic r3, r3, #0x1000\n bic r3, r3, #5\n mcr p15, 0, r3, c1, c0, 0\n"
		     "mov r3, #0\n mcr p15, 0, r3, c7, c5, 0\n mcr p15, 0, r3, c8, c7, 0\n dsb\n isb" ::: "r3");
	((void (*)(uint32_t, uint32_t, uint32_t))0x42000000)(0, ~0u, 0x44000000);
	return -3;
}
