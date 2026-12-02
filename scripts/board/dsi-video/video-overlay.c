#include <linux/module.h>
#include <linux/of.h>

#include "test-overlay-data.h"

static int overlay_id;

static int __init test_overlay_init(void)
{
	return of_overlay_fdt_apply(test_dtbo, sizeof(test_dtbo), &overlay_id, NULL);
}

static void __exit test_overlay_exit(void)
{
	of_overlay_remove(&overlay_id);
}

module_init(test_overlay_init);
module_exit(test_overlay_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Temporary Ox64 DSI video test overlay");
