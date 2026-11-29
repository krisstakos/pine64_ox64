# Build blai-run, the BLAI runtime for Linux on the BL808.
#   make SRC=<dir fetched by fetch.sh> [CROSS_COMPILE=riscv64-linux-gnu-]
CROSS_COMPILE ?= riscv64-linux-gnu-
CC = $(CROSS_COMPILE)gcc
SRC ?= blai_nn
O ?= .
CFLAGS ?= -O2 -g
BLAI_CFLAGS = -Icompat -I$(SRC)/include -I$(SRC)/src/core/include -I$(SRC)/src/inst/include \
	-w -fcommon
LDFLAGS ?= -static
UPSTREAM = $(addprefix $(SRC)/src/core/,blai_core.c) \
	$(addprefix $(SRC)/src/inst/,blai_inst_cpu.c blai_inst_cpu_activation.c \
	blai_inst_cpu_ops.c blai_inst_cpu_ops_yolo.c blai_inst_npu.c blai_inst_npu_ops.c \
	blai_inst_postprocess.c blai_inst_process.c blai_inst_util.c blai_nmsis_ops.c \
	blai_riscv_common.c)
LOCAL = blai-run.c npu_hal.c encoder_stub.c

$(O)/blai-run: $(UPSTREAM) $(LOCAL) $(wildcard compat/*.h compat/*/*.h) npu_hal.h
	$(CC) $(CFLAGS) $(BLAI_CFLAGS) -o $@ $(UPSTREAM) $(LOCAL) $(LDFLAGS) -lm
