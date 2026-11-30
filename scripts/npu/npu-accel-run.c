// SPDX-License-Identifier: GPL-2.0-only
/*
 * Board side of npu-layer-test.py for the drivers/accel "blai" driver:
 * run a prepared layer job directory through /dev/accel/accel0 and write
 * DIR/output.bin.
 *
 *   npu-accel-run DIR [repeat]
 *
 * DIR holds inst.bin, weights.bin, bias.bin, input.bin and job.sh
 * (IN_SLOT, OUT_SLOT, OUT_BYTES, PATCH and optional GCFG, ICFG as written
 * by npu-layer-test.py). The instruction stream, biases and weights share
 * one BO at offsets 0, 4 KiB and 8 KiB, which also exercises the driver's
 * handling of one BO used for several buffers.
 *
 * Build: riscv64-linux-gnu-gcc -O2 -static -I<dir with drm/blai_accel.h>
 *        -I/usr/riscv64-linux-gnu/include/drm npu-accel-run.c
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <drm/blai_accel.h>

#define INST_OFF	0
#define BIAS_OFF	4096
#define WEIGHT_OFF	8192

static void die(const char *what)
{
	perror(what);
	exit(1);
}

static size_t load(const char *dir, const char *name, void *dst, size_t max)
{
	char path[512];
	size_t n;
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "rb");
	if (!f)
		die(path);
	n = fread(dst, 1, max, f);
	if (n == max && fgetc(f) != EOF) {
		fprintf(stderr, "%s larger than %zu bytes\n", path, max);
		exit(1);
	}
	fclose(f);
	return n;
}

static size_t fsize(const char *dir, const char *name)
{
	char path[512];
	struct stat st;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	if (stat(path, &st))
		die(path);
	return st.st_size;
}

static unsigned long jobvar(const char *dir, const char *key, int required,
			    unsigned long def)
{
	char path[512], line[256];
	size_t kl = strlen(key);
	FILE *f;

	snprintf(path, sizeof(path), "%s/job.sh", dir);
	f = fopen(path, "r");
	if (!f)
		die(path);
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, key, kl) && line[kl] == '=') {
			fclose(f);
			return strtoul(line + kl + 1, NULL, 0);
		}
	}
	fclose(f);
	if (required) {
		fprintf(stderr, "%s: no %s\n", path, key);
		exit(1);
	}
	return def;
}

static int64_t now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void *bo_new(int fd, size_t size, uint32_t *handle)
{
	struct drm_blai_bo_create c = { .size = size };
	struct drm_blai_bo_mmap_offset m = { 0 };
	void *p;

	if (ioctl(fd, DRM_IOCTL_BLAI_BO_CREATE, &c))
		die("BO_CREATE");
	m.handle = c.handle;
	if (ioctl(fd, DRM_IOCTL_BLAI_BO_MMAP_OFFSET, &m))
		die("BO_MMAP_OFFSET");
	p = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
	if (p == MAP_FAILED)
		die("mmap");
	*handle = c.handle;
	return p;
}

int main(int argc, char **argv)
{
	const char *dir;
	unsigned long in_slot, out_slot, out_bytes, patch, gcfg, icfg;
	struct drm_blai_submit s = { 0 };
	struct drm_blai_bo_wait w = { 0 };
	uint32_t ph, dh;
	uint8_t *param, *data;
	size_t data_size, param_size, n;
	int fd, i, repeat;
	int64_t t0, t1, best = INT64_MAX;
	char path[512];
	FILE *f;

	if (argc < 2) {
		fprintf(stderr, "usage: %s DIR [repeat]\n", argv[0]);
		return 2;
	}
	dir = argv[1];
	repeat = argc > 2 ? atoi(argv[2]) : 1;

	in_slot = jobvar(dir, "IN_SLOT", 1, 0);
	out_slot = jobvar(dir, "OUT_SLOT", 1, 0);
	out_bytes = jobvar(dir, "OUT_BYTES", 1, 0);
	patch = jobvar(dir, "PATCH", 1, 0);
	gcfg = jobvar(dir, "GCFG", 0, 0);
	icfg = jobvar(dir, "ICFG", 0, 0);

	fd = open("/dev/accel/accel0", O_RDWR);
	if (fd < 0)
		die("/dev/accel/accel0");

	param_size = WEIGHT_OFF + fsize(dir, "weights.bin");
	param = bo_new(fd, param_size, &ph);
	data_size = patch * ((in_slot > out_slot ? in_slot : out_slot) + 1);
	data = bo_new(fd, data_size, &dh);

	load(dir, "inst.bin", param + INST_OFF, BIAS_OFF - INST_OFF);
	load(dir, "bias.bin", param + BIAS_OFF, WEIGHT_OFF - BIAS_OFF);
	load(dir, "weights.bin", param + WEIGHT_OFF, param_size - WEIGHT_OFF);

	s.inst_bo = s.weight_bo = s.bias_bo = ph;
	s.inst_offset = INST_OFF;
	s.bias_offset = BIAS_OFF;
	s.weight_offset = WEIGHT_OFF;
	s.data_bo = dh;
	s.patch_size = patch;
	s.general_cfg = gcfg & DRM_BLAI_CFG_MASK;
	s.relu_n = (icfg >> 16) & 0x1f;

	for (i = 0; i < repeat; i++) {
		/* Fresh input every run: the layer may write over its slot. */
		memset(data, 0, data_size);
		/* The input may span several slots. */
		n = load(dir, "input.bin", data + in_slot * patch,
			 data_size - in_slot * patch);
		(void)n;

		t0 = now_ns();
		if (ioctl(fd, DRM_IOCTL_BLAI_SUBMIT, &s))
			die("SUBMIT");
		w.handle = dh;
		w.timeout_ns = now_ns() + 2000000000LL;
		if (ioctl(fd, DRM_IOCTL_BLAI_BO_WAIT, &w))
			die("BO_WAIT");
		t1 = now_ns();
		if (t1 - t0 < best)
			best = t1 - t0;
	}
	printf("%d run(s), best submit->done %.3f ms\n", repeat, best / 1e6);

	snprintf(path, sizeof(path), "%s/output.bin", dir);
	f = fopen(path, "wb");
	if (!f)
		die(path);
	fwrite(data + out_slot * patch, 1, out_bytes, f);
	fclose(f);
	return 0;
}
