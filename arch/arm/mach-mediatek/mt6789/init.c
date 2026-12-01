// SPDX-License-Identifier: GPL-2.0

#include <bootm.h>
#include <env.h>
#include <fdtdec.h>
#include <init.h>
#include <lmb.h>
#include <log.h>
#include <wdt.h>
#include <asm/io.h>
#include <asm/armv8/mmu.h>
#include <asm/system.h>
#include <asm/global_data.h>
#include <linux/bitops.h>
#include <linux/kernel.h>
#include <linux/libfdt.h>
#include <linux/sizes.h>

#include "mt6789.h"

#define INFRACFG_AO_BASE	0x10001000
#define MODULE_SW_CG_2_CLR	0xa8
#define SSUSB_CG		BIT(1)

#define MT6789_MAX_REGIONS	64

DECLARE_GLOBAL_DATA_PTR;

static struct mm_region mt6789_mem_map[MT6789_MAX_REGIONS] = {
	{
		.virt = 0,
		.phys = 0,
		.size = SZ_1G,
		.attrs = PTE_BLOCK_MEMTYPE(MT_DEVICE_NGNRNE) |
			 PTE_BLOCK_NON_SHARE | PTE_BLOCK_PXN | PTE_BLOCK_UXN,
	},
};

struct mm_region *mem_map = mt6789_mem_map;

static struct mm_region *mt6789_map(struct mm_region *r, u64 start, u64 end,
				    u64 attrs)
{
	r->virt = start;
	r->phys = start;
	r->size = end - start;
	r->attrs = attrs;

	return r + 1;
}

/* The EMI MPU guards some no-map carveouts after LK, keep them unmapped */
static void mt6789_map_dram(void)
{
	const void *blob = gd->fdt_blob;
	struct mm_region *r = &mt6789_mem_map[1];
	struct mm_region *last = &mt6789_mem_map[MT6789_MAX_REGIONS - 2];
	u64 pos = gd->ram_base;
	u64 end = gd->ram_base + gd->ram_size;
	int rsv = fdt_path_offset(blob, "/reserved-memory");
	fdt_addr_t base;
	fdt_size_t size;
	int node;

	while (pos < end && r < last) {
		u64 next = end, skip = end;

		fdt_for_each_subnode(node, blob, rsv) {
			if (!fdt_getprop(blob, node, "no-map", NULL))
				continue;

			base = fdtdec_get_addr_size_auto_parent(blob, rsv, node,
								"reg", 0, &size,
								false);
			if (base == FDT_ADDR_T_NONE ||
			    ALIGN(base + size, SZ_4K) <= pos ||
			    ALIGN_DOWN(base, SZ_4K) >= next)
				continue;

			next = max(ALIGN_DOWN(base, SZ_4K), pos);
			skip = ALIGN(base + size, SZ_4K);
		}

		if (next > pos)
			r = mt6789_map(r, pos, next, PTE_BLOCK_MEMTYPE(MT_NORMAL) |
				       PTE_BLOCK_OUTER_SHARE);
		pos = skip;
	}

	node = fdt_node_offset_by_compatible(blob, -1, "simple-framebuffer");
	if (node >= 0) {
		base = fdtdec_get_addr_size_auto_noparent(blob, node, "reg", 0,
							  &size, false);
		if (base != FDT_ADDR_T_NONE && base >= end)
			r = mt6789_map(r, ALIGN_DOWN(base, SZ_4K),
				       ALIGN(base + size, SZ_4K),
				       PTE_BLOCK_MEMTYPE(MT_NORMAL_NC) |
				       PTE_BLOCK_INNER_SHARE | PTE_BLOCK_PXN |
				       PTE_BLOCK_UXN);
	}

	r->size = 0;
}

int print_cpuinfo(void)
{
	printk("CPU:   MediaTek Helio G99 (MT6789)\n");
	return 0;
}

int dram_init(void)
{
	int ret;

	ret = fdtdec_setup_mem_size_base();
	if (ret)
		return ret;

	// Fix ram_size to 2GB, above that things start to break
	gd->ram_size = get_ram_size((void *)gd->ram_base, SZ_2G);

	mt6789_map_dram();

	return 0;
}

phys_addr_t board_get_usable_ram_top(phys_size_t total_size)
{
	/* Keep relocation below wifi/ccci/SCP/atf-log no-map at 0xbf000000-0xc0000000 */
	return min_t(phys_addr_t, gd->ram_top, 0xbf000000);
}

void board_quiesce_devices(void)
{
	/* MTK WDT caps at ~16 s, the OS would reset before its driver loads */
	if (IS_ENABLED(CONFIG_WDT))
		wdt_stop_all();
}

void reset_cpu(void)
{
	psci_system_reset();
}

static int mt6789_set_load_addr(const char *name, phys_size_t size)
{
	phys_addr_t addr;
	int ret;

	ret = lmb_alloc_mem(LMB_MEM_ALLOC_ANY, SZ_2M, &addr, size, LMB_NONE);
	if (ret) {
		log_warning("Cannot reserve memory for %s\n", name);
		return ret;
	}

	return env_set_hex(name, addr);
}

int board_late_init(void)
{
	qilin_init();

	/* clk-mt6789 is not built yet: open the SSUSB gate for fastboot */
	writel(SSUSB_CG, INFRACFG_AO_BASE + MODULE_SW_CG_2_CLR);

	/* lmb already holds U-Boot and the DT reserved-memory regions */
	mt6789_set_load_addr("kernel_addr_r", SZ_128M);
	mt6789_set_load_addr("ramdisk_addr_r", SZ_128M);

#ifdef CONFIG_FASTBOOT_BUF_SIZE
	/* bootm parses Android boot images from ${loadaddr} */
	if (!mt6789_set_load_addr("fastboot_addr_r", CONFIG_FASTBOOT_BUF_SIZE))
		env_set("loadaddr", env_get("fastboot_addr_r"));
#endif

	return 0;
}
