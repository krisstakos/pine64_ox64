// SPDX-License-Identifier: Apache-2.0
/*
 * Run a BLAI model (Sipeed M1s SDK format) on the BL808 under Linux: the
 * CPU layers in this process, the NPU layers on the BLAI-100 through the
 * bflb-npu driver.
 *
 *   blai-run [-c] [-v] [-m KiB] [-i input.bin] [-s bytes] [-r seed] model.blai
 *     -c   CPU only, no NPU (models whose NPU layers have a CPU fallback,
 *          i.e. npu_accel ones)
 *     -m   data memory in KiB for -c (default 2048)
 *     -i   raw input bytes (default: a pseudo-random pattern)
 *     -s   input size in bytes (default: the first layer's w*h*c)
 *     -r   seed of the pseudo-random input (default 12345; 0: zeros)
 *     -v   runtime log; twice for more
 * Prints the time taken, the output tensor's size, checksum and first bytes.
 */
#include <errno.h>
#include <signal.h>
#include <ucontext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "bl808_common.h"
#include "blai_core.h"
#include "blai_def.h"
#include "bl_npu.h"
#include "npu_hal.h"

static uint8_t *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;
	long n;

	if (!f) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	rewind(f);
	buf = malloc(n);
	if (!buf || fread(buf, 1, n, f) != (size_t)n) {
		fprintf(stderr, "%s: read failed\n", path);
		exit(1);
	}
	fclose(f);
	*len = n;
	return buf;
}

static int patch_count;

static void slot(int *max, int s)
{
	if (s > *max && s < patch_count)
		*max = s;
}

/* Highest data patch any layer reads or writes. */
static int max_slot(struct blai_net_info_t *net)
{
	int m = 0;

	patch_count = net->patch_count;

	for (int i = 0; i < net->layer_cnt; i++) {
		struct cpu_inst_layer_t *l = &net->layers[i];

		slot(&m, l->in_layer1_mem);
		slot(&m, l->in_layer2_mem);
		slot(&m, l->out_layer_mem);
		for (int k = 0; l->in_layer_mem_n && k < l->input_num - 2; k++)
			slot(&m, l->in_layer_mem_n[k]);
	}
	for (int i = 0; i < net->npu_layer_cnt; i++) {
		slot(&m, net->npu_layers[i].in_layer1_mem);
		slot(&m, net->npu_layers[i].in_layer2_mem);
		slot(&m, net->npu_layers[i].out_layer_mem);
	}
	return m;
}

static uint8_t *to_npu(uint8_t *src, size_t n)
{
	uint8_t *dst;

	if (!src || !n)
		return src;
	dst = npu_hal_alloc(n);
	if (!dst) {
		fprintf(stderr, "scratch buffer too small for the NPU sections\n");
		exit(1);
	}
	memcpy(dst, src, n);
	free(src);
	return dst;
}

static struct blai_net_info_t *g_net;

void load_postprocess_classification(blai_model_hdl_t hdl, const char **classes_name, int classes_num);

static void on_result(struct blai_result_t *r)
{
	switch (r->app_type) {
	case OBJECT_DETECTION:
	case FACE_LANDMARK:
	case RETINA_FACE:
	case RETINA_PERSON:
	case RETINA:
		printf("result: class %d prob %.3f box %u,%u %ux%u\n",
		       r->r.objdet.best_class, r->r.objdet.prob,
		       r->r.objdet.rect.x, r->r.objdet.rect.y,
		       r->r.objdet.rect.w, r->r.objdet.rect.h);
		break;
	default:
		printf("result: app %d, best class %d\n", r->app_type,
		       r->r.classification.best_class);
	}
}

#define MAX_CLASSES 1000
static char *class_names[MAX_CLASSES + 1];

static void on_segv(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;

	fprintf(stderr, "SIGSEGV at %p, pc 0x%lx ra 0x%lx, layer %d\n", si->si_addr,
		(unsigned long)uc->uc_mcontext.__gregs[0],
		(unsigned long)uc->uc_mcontext.__gregs[1],
		g_net ? g_net->cur_layer : -1);
	_exit(139);
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_sigaction = on_segv, .sa_flags = SA_SIGINFO };

	sigaction(SIGSEGV, &sa, NULL);
	const char *input = NULL;
	size_t mem = 2048 * 1024, len, model_npu = 0, buf_size, in_override = 0;
	uint32_t seed = 12345;
	int cpu_only = 0, opt;
	uint8_t *file, *buf;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((opt = getopt(argc, argv, "cvm:i:s:r:")) != -1) {
		switch (opt) {
		case 'c': cpu_only = 1; break;
		case 'v': blai_linux_verbose++; break;
		case 'm': mem = strtoul(optarg, NULL, 0) * 1024; break;
		case 'i': input = optarg; break;
		case 's': in_override = strtoul(optarg, NULL, 0); break;
		case 'r': seed = strtoul(optarg, NULL, 0); break;
		default:
			fprintf(stderr, "usage: %s [-c] [-v] [-m KiB] [-i input] model.blai\n", argv[0]);
			return 2;
		}
	}
	if (optind >= argc) {
		fprintf(stderr, "no model given\n");
		return 2;
	}
	file = read_file(argv[optind], &len);
	if (len < 32) {
		fprintf(stderr, "not a BLAI model\n");
		return 1;
	}

	blai_model_hdl_t hdl = blai_create();
	BLAI_Model_t *model = (BLAI_Model_t *)hdl;
	struct blai_net_info_t *net0 = model->net;

	/* blai_create() leaves most of the model struct uninitialised */
	memset(model, 0, sizeof(*model));
	model->net = net0;
	for (int i = 0; i <= MAX_CLASSES; i++) {
		class_names[i] = malloc(16);
		snprintf(class_names[i], 16, "class %d", i);
	}
	blai_setResultCB(hdl, on_result);

	/* data patches at the start of the buffer, NPU sections at the end */
	if (cpu_only) {
		buf_size = mem;
		buf = calloc(1, buf_size);
	} else {
		uint32_t *h = (uint32_t *)file;

		buf = npu_hal_open(&buf_size);
		model_npu = h[4] + h[5] + h[6] + 3 * 64;
		if (model_npu >= buf_size) {
			fprintf(stderr, "scratch buffer (%zu) too small\n", buf_size);
			return 1;
		}
		buf_size -= model_npu;
		npu_hal_reserve(buf_size);
		memset(buf, 0, buf_size);
	}
	model->share_buffer = 1;
	model->buffer = buf;

	if (blai_load_model_from_buffer(hdl, file) != BLAI_STATUS_NO_ERROR) {
		fprintf(stderr, "model load failed\n");
		return 1;
	}
	free(file);

	struct blai_net_info_t *net = model->net;

	g_net = net;
	int slots = max_slot(net) + 1;

	struct cpu_inst_layer_t *l0 = &net->layers[0];
	int classes = net->layers[net->layer_cnt - 1].out_c;

	load_postprocess_classification(hdl, (const char **)class_names,
					classes > MAX_CLASSES ? MAX_CLASSES : classes);
	printf("model: %dx%dx%d input, %d layers (%d NPU), patch %d B, %d of %d patches used, tflite %d, npu_accel %d\n",
	       l0->w, l0->h, l0->c, net->layer_cnt, net->npu_layer_cnt,
	       net->patch_size, slots, net->patch_count, net->use_tflite,
	       net->use_npu_accel);
	for (int i = 0; i < net->layer_cnt; i++) {
		struct cpu_inst_layer_t *l = &net->layers[i];

		if (blai_linux_verbose > 1)
			printf("L%-3d type %2d %s in %d/%d out %d  %dx%dx%d -> %dx%dx%d\n", i,
			       l->type, l->NPU_on ? "NPU" : l->DSP_on ? "CPU" : "-  ",
			       l->in_layer1_mem, l->in_layer2_mem, l->out_layer_mem,
			       l->w, l->h, l->c, l->out_w, l->out_h, l->out_c);
		if (l->type == YOLO && blai_linux_verbose)
			printf("layer %d: yolo %dx%dx%d, %d anchors, %d classes, output %p\n",
			       i, l->w, l->h, l->c, l->n, l->classes, (void *)l->output);
	}
	if ((size_t)slots * net->patch_size > buf_size) {
		fprintf(stderr, "needs %d KiB of data memory, have %zu KiB (load bflb-npu with a larger scratch_kb, or -m)\n",
			slots * net->patch_size / 1024, buf_size / 1024);
		return 1;
	}

	if (!cpu_only) {
		model->inst.npu.inst_buf = to_npu(model->inst.npu.inst_buf, model->inst.npu.inst_buf_size);
		model->inst.npu.weights_buf = to_npu(model->inst.npu.weights_buf, model->inst.npu.weights_buf_size);
		model->inst.npu.bias_buf = to_npu(model->inst.npu.bias_buf, model->inst.npu.bias_buf_size);
		bl_npu_layer_setup(model->inst.npu.inst_buf, model->inst.npu.weights_buf,
				   model->inst.npu.bias_buf);
	}

	size_t in_size = (size_t)l0->w * l0->h * (l0->c ? l0->c : 1);

	if (in_override)
		in_size = in_override;
	if (input) {
		size_t n;
		uint8_t *in = read_file(input, &n);

		if (n != in_size)
			fprintf(stderr, "warning: input is %zu bytes, the model takes %zu\n", n, in_size);
		memcpy(buf, in, n < in_size ? n : in_size);
		free(in);
	} else {
		uint32_t x = seed;

		for (size_t i = 0; seed && i < in_size; i++) {
			x = x * 1103515245 + 12345;
			buf[i] = x >> 24;
		}
	}

	TickType_t t0 = xTaskGetTickCount();
	BLAI_Status_e st = blai_startCompute(hdl);
	TickType_t t1 = xTaskGetTickCount();

	struct cpu_inst_layer_t *lo = &net->layers[net->layer_cnt - 1];
	uint8_t *out = buf + (size_t)lo->out_layer_mem * net->patch_size;
	size_t out_size = (size_t)lo->out_w * lo->out_h * lo->out_c;
	uint32_t sum = 2166136261u;

	for (size_t i = 0; i < out_size; i++)
		sum = (sum ^ out[i]) * 16777619u;
	printf("status %d, %u ms (cpu %u ms, npu %u ms), %lu NPU segments\n", st,
	       (unsigned)(t1 - t0), (unsigned)model->inst.cpu.process_time,
	       (unsigned)model->inst.npu.process_time, npu_segments);
	printf("input: %zu bytes, %s\n", in_size, input ? input : seed ? "pseudo-random" : "zeros");
	printf("output: layer %d, patch %d, %dx%dx%d = %zu bytes, fnv32 %08x\n",
	       net->layer_cnt - 1, lo->out_layer_mem, lo->out_w, lo->out_h,
	       lo->out_c, out_size, sum);
	printf("first bytes:");
	for (size_t i = 0; i < out_size && i < 48; i++)
		printf(" %d", (int8_t)out[i]);
	printf("\n");
	return st == BLAI_STATUS_NO_ERROR ? 0 : 1;
}
