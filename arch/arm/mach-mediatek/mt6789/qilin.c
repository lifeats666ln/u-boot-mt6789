// SPDX-License-Identifier: GPL-2.0
/*
 * Qilin, U-Boot started by stock LK as its kernel
 *
 * Copyright (c) 2026 putraaxzy <ptraasw17@gmail.com>
 */

#include <command.h>
#include <cpu_func.h>
#include <env.h>
#include <fdt_support.h>
#include <fdtdec.h>
#include <malloc.h>
#include <android_image.h>
#include <asm/global_data.h>
#include <asm/io.h>
#include <asm/unaligned.h>
#include <linux/bitops.h>
#include <linux/libfdt.h>

#include "mt6789.h"

#define TOPRGU_NONRST2		0x10007024
#define LK_MODE			GENMASK(3, 0)
#define LK_MODE_RECOVERY	2
#define LK_MODE_BOOTLOADER	3

#define SLOT_KEY		"androidboot.slot_suffix="
#define NORMAL_KEY		"androidboot.force_normal_boot=1"

DECLARE_GLOBAL_DATA_PTR;

ulong lk_fdt_addr __section(".data");

static void *lk_fdt;

static void lk_keep_fdt(void)
{
	void *fdt = (void *)lk_fdt_addr;

	if (lk_fdt_addr < gd->ram_base ||
	    lk_fdt_addr >= gd->ram_base + gd->ram_size || fdt_check_header(fdt))
		return;

	lk_fdt = malloc(fdt_totalsize(fdt));
	if (lk_fdt)
		memcpy(lk_fdt, fdt, fdt_totalsize(fdt));
}

static const char *lk_bootconfig(void)
{
	const fdt32_t *end;
	ulong trailer;

	end = fdt_getprop(lk_fdt, fdt_path_offset(lk_fdt, "/chosen"),
			  "linux,initrd-end", NULL);
	if (!end)
		return NULL;

	trailer = fdt32_to_cpu(*end) - (BOOTCONFIG_TRAILER_SIZE);
	if (memcmp((void *)trailer + BOOTCONFIG_SIZE_SIZE +
		   BOOTCONFIG_CHECKSUM_SIZE, BOOTCONFIG_MAGIC,
		   BOOTCONFIG_MAGIC_SIZE))
		return NULL;

	return (const char *)trailer - get_unaligned_le32((void *)trailer);
}

static bool rsv_overlaps(const void *blob, int rsv, u64 base, u64 size)
{
	int node;

	fdt_for_each_subnode(node, blob, rsv) {
		fdt_addr_t b;
		fdt_size_t s;

		b = fdtdec_get_addr_size_auto_parent(blob, rsv, node, "reg", 0,
						     &s, false);
		if (b != FDT_ADDR_T_NONE && base < b + s && b < base + size)
			return true;
	}

	return false;
}

static int lk_copy_carveouts(void *blob)
{
	int lk_rsv, rsv, node;

	lk_rsv = fdt_path_offset(lk_fdt, "/reserved-memory");
	if (lk_rsv < 0)
		return 0;

	rsv = fdt_path_offset(blob, "/reserved-memory");
	if (rsv < 0)
		return rsv;

	fdt_for_each_subnode(node, lk_fdt, lk_rsv) {
		const char *name = fdt_get_name(lk_fdt, node, NULL);
		const void *compat;
		fdt_addr_t base;
		fdt_size_t size;
		int len, sub, ret;

		base = fdtdec_get_addr_size_auto_parent(lk_fdt, lk_rsv, node,
							"reg", 0, &size, false);
		if (base == FDT_ADDR_T_NONE || !size ||
		    rsv_overlaps(blob, rsv, base, size))
			continue;

		sub = fdt_add_subnode(blob, rsv, name);
		if (sub == -FDT_ERR_EXISTS)
			continue;
		if (sub < 0)
			return sub;

		ret = fdt_appendprop_addrrange(blob, rsv, sub, "reg", base, size);
		if (!ret && fdt_getprop(lk_fdt, node, "no-map", NULL))
			ret = fdt_setprop_empty(blob, sub, "no-map");
		compat = fdt_getprop(lk_fdt, node, "compatible", &len);
		if (!ret && compat)
			ret = fdt_setprop(blob, sub, "compatible", compat, len);
		if (ret)
			return ret;
	}

	return 0;
}

static int lk_copy_kaslr_seed(void *blob)
{
	const void *seed;
	int len;

	seed = fdt_getprop(lk_fdt, fdt_path_offset(lk_fdt, "/chosen"),
			   "kaslr-seed", &len);
	if (!seed)
		return 0;

	return fdt_setprop(blob, fdt_find_or_add_subnode(blob, 0, "chosen"),
			   "kaslr-seed", seed, len);
}

int ft_board_setup(void *blob, struct bd_info *bd)
{
	int ret;

	if (!lk_fdt)
		return 0;

	ret = lk_copy_carveouts(blob);
	if (ret)
		return ret;

	return lk_copy_kaslr_seed(blob);
}

/* LK spent the one-shot MTK_SIP_KERNEL_BOOT SMC on starting U-Boot */
bool mtk_smc_jump_available(void)
{
	return !lk_fdt || !fdt_getprop(lk_fdt,
				       fdt_path_offset(lk_fdt, "/chosen"),
				       "linux,initrd-end", NULL);
}

void qilin_init(void)
{
	const char *bc, *slot;
	char buf[3];

	lk_keep_fdt();
	if (!lk_fdt)
		return;

	bc = lk_bootconfig();
	if (!bc)
		return;

	slot = strstr(bc, SLOT_KEY);
	if (slot) {
		strlcpy(buf, slot + strlen(SLOT_KEY), sizeof(buf));
		env_set("lk_slot", buf);
	}

	if (!strstr(bc, NORMAL_KEY))
		env_set("lk_recovery", "1");
}

static int do_lkreboot(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	u32 mode;

	if (argc != 2)
		return CMD_RET_USAGE;

	if (!strcmp(argv[1], "recovery"))
		mode = LK_MODE_RECOVERY;
	else if (!strcmp(argv[1], "bootloader"))
		mode = LK_MODE_BOOTLOADER;
	else
		return CMD_RET_USAGE;

	clrsetbits_le32(TOPRGU_NONRST2, LK_MODE, mode);
	reset_cpu();

	return CMD_RET_SUCCESS;
}

U_BOOT_CMD(lkreboot, 2, 0, do_lkreboot, "reboot into an LK boot mode",
	   "recovery|bootloader");
