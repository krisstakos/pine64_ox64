// SPDX-License-Identifier: Apache-2.0
/*
 * bl_npu.h for Linux: drives the BLAI-100 through the bflb-npu bring-up
 * driver's debugfs files. All memory the NPU touches (data patches,
 * instructions, weights, biases) lives in the driver's scratch buffer,
 * mapped here; bl_npu_* translate pointers into it to bus addresses.
 */
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "npu_hal.h"
#include "bl_npu.h"

static char dir[256];
static int ctl_fd = -1, poke_fd = -1;
static uint8_t *arena;
static size_t arena_size, arena_used;
static unsigned long arena_dma;
static int started;
/* set by the runtime, possibly before blai-run moves them into the
 * scratch buffer; translated at START */
static uint8_t *inst_p, *weight_p, *bias_p, *data_p;
static uint32_t seg_size_v;
static uint32_t general_cfg, tf_cfg0;
int blai_linux_verbose;
unsigned long npu_segments;

static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	exit(1);
}

static unsigned long read_field(const char *file, const char *key)
{
	char path[300], line[256];
	unsigned long v = 0;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, file);
	f = fopen(path, "r");
	if (!f)
		die("%s: %s\n", path, strerror(errno));
	while (fgets(line, sizeof(line), f)) {
		char *p = strstr(line, key);

		if (p) {
			v = strtoul(p + strlen(key), NULL, 0);
			break;
		}
	}
	fclose(f);
	return v;
}

static void ctl(const char *cmd)
{
	if (write(ctl_fd, cmd, strlen(cmd)) < 0)
		die("npu control '%s': %s\n", cmd, strerror(errno));
}

static void poke(unsigned int off, uint32_t val)
{
	char buf[32];
	int n = snprintf(buf, sizeof(buf), "0x%x 0x%x", off, val);

	if (write(poke_fd, buf, n) < 0)
		die("npu poke 0x%x: %s\n", off, strerror(errno));
}

static uint32_t bus_addr(const void *p)
{
	const uint8_t *b = p;

	if (b < arena || b >= arena + arena_size)
		die("NPU buffer %p outside the scratch buffer\n", p);
	return arena_dma + (b - arena);
}

void *npu_hal_open(size_t *size)
{
	glob_t g;
	char path[300];
	int fd;

	if (glob("/sys/kernel/debug/bflb-npu/*", 0, NULL, &g) || !g.gl_pathc)
		die("no bflb-npu debugfs directory (driver loaded, debugfs mounted?)\n");
	snprintf(dir, sizeof(dir), "%s", g.gl_pathv[0]);
	globfree(&g);

	arena_size = read_field("status", "scratch_size:");
	arena_dma = read_field("status", "scratch_dma:");
	snprintf(path, sizeof(path), "%s/scratch", dir);
	fd = open(path, O_RDWR);
	if (fd < 0)
		die("%s: %s\n", path, strerror(errno));
	arena = mmap(NULL, arena_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (arena == MAP_FAILED)
		die("mmap scratch: %s\n", strerror(errno));
	close(fd);
	snprintf(path, sizeof(path), "%s/control", dir);
	ctl_fd = open(path, O_WRONLY);
	snprintf(path, sizeof(path), "%s/poke", dir);
	poke_fd = open(path, O_WRONLY);
	if (ctl_fd < 0 || poke_fd < 0)
		die("%s: %s\n", dir, strerror(errno));

	ctl("reset");
	general_cfg = read_field("regs", "[0x000]") & 0x3fffffff;
	tf_cfg0 = read_field("regs", "[0x024]");
	*size = arena_size;
	return arena;
}

void *npu_hal_alloc(size_t n)
{
	size_t off = (arena_used + 63) & ~(size_t)63;

	if (off + n > arena_size)
		return NULL;
	arena_used = off + n;
	return arena + off;
}

void npu_hal_reserve(size_t n)
{
	arena_used = n;
}

void bl_npu_init(void) { }
void bl_npu_clk_en(int en) { (void)en; }
void bl_npu_ack_irq(void) { }	/* the driver clears the interrupt */

void bl_npu_layer_setup(uint8_t *inst, uint8_t *weight, uint8_t *bias)
{
	if (inst)
		inst_p = inst;
	if (weight)
		weight_p = weight;
	if (bias)
		bias_p = bias;
}

void bl_npu_set_input_buffer(uint8_t *buffer, uint32_t seg_size)
{
	data_p = buffer;
	seg_size_v = seg_size;
}

void bl_npu_set_net_param(uint8_t unsigned_input, uint8_t relu_n, uint8_t is_tflite)
{
	general_cfg = (general_cfg & ~1u) | (unsigned_input & 1);
	poke(0x00, general_cfg);
	poke(0x04, (uint32_t)(relu_n & 0x1f) << 16);
	tf_cfg0 = (tf_cfg0 & ~(1u << 31)) | ((uint32_t)!!is_tflite << 31);
	poke(0x24, tf_cfg0);
}

void bl_npu_reset_unsign(void)
{
	general_cfg &= ~1u;
	poke(0x00, general_cfg);
}

void bl_npu_start(void)
{
	if (!started) {
		poke(0x18, bus_addr(inst_p));
		if (weight_p)
			poke(0x10, bus_addr(weight_p));
		if (bias_p)
			poke(0x14, bus_addr(bias_p));
		poke(0x1c, bus_addr(data_p));
		poke(0x20, seg_size_v);
	}
	ctl(started ? "resume" : "start");
	started = 1;
	npu_segments++;
}

void bl_npu_stop(void)
{
	ctl("stop");
	started = 0;
}

int bl_npu_wait(void)
{
	if (write(ctl_fd, "wait", 4) < 0)
		die("NPU did not raise its interrupt: %s\n", strerror(errno));
	return 0;
}
