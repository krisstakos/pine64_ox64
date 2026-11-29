#!/bin/sh
# Download the BLAI runtime (components/stage/blai/blai_nn of the Sipeed
# M1s BL808 SDK, Apache-2.0) at a pinned commit into $1.
set -e
SHA=bf7e689cf49d57dd529e2492e5264ef602ed5b3c
URL=https://raw.githubusercontent.com/sipeed/M1s_BL808_SDK/$SHA
DIR=${1:?usage: fetch.sh DIR}
P=components/stage/blai/blai_nn
mkdir -p "$DIR"
curl -sfo "$DIR/LICENSE" $URL/LICENSE
for f in include/blai_def.h include/blai_def_internal.h \
	src/core/blai_core.c src/core/include/blai_core.h \
	src/inst/blai_inst_cpu.c src/inst/blai_inst_cpu_activation.c \
	src/inst/blai_inst_cpu_ops.c src/inst/blai_inst_cpu_ops_yolo.c \
	src/inst/blai_inst_npu.c src/inst/blai_inst_npu_ops.c \
	src/inst/blai_inst_postprocess.c src/inst/blai_inst_process.c \
	src/inst/blai_inst_util.c src/inst/blai_nmsis_ops.c \
	src/inst/blai_riscv_common.c \
	src/inst/include/blai_inst_cpu.h \
	src/inst/include/blai_inst_cpu_activation.h \
	src/inst/include/blai_inst_cpu_ops.h src/inst/include/blai_inst_npu.h \
	src/inst/include/blai_inst_obj_det_ops.h \
	src/inst/include/blai_inst_postprocess.h \
	src/inst/include/blai_inst_process.h src/inst/include/blai_inst_util.h \
	src/inst/include/blai_riscv_common.h \
	src/inst/include/blai_riscv_nnfunctions.h \
	src/inst/include/riscv_nn_types.h; do
	mkdir -p "$DIR/$(dirname $f)"
	curl -sfo "$DIR/$f" "$URL/$P/$f"
done
echo "blai_nn $SHA in $DIR"
