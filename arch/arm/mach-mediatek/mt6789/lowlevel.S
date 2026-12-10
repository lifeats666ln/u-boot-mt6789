/* SPDX-License-Identifier: GPL-2.0 */

#include <linux/linkage.h>

/* x0 holds the DT from stock LK */
ENTRY(save_boot_params)
	adrp	x9, lk_fdt_addr
	add	x9, x9, :lo12:lk_fdt_addr
	str	x0, [x9]
	b	save_boot_params_ret
ENDPROC(save_boot_params)
