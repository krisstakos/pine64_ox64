// SPDX-License-Identifier: Apache-2.0
/* Stand-in for the binary-only blai_npu_encoder: report every layer as not
 * encodable, so npu_accel models run their NPU layers on the CPU. */
#include <stdbool.h>
#include <stdlib.h>
#include "blai_def.h"
#include "blai_inst_npu_encode.h"

bool BLAI_MEM_alloc(struct blai_net_info_t *net, struct cpu_inst_layer_t *l, struct PSRAM_ctrl *ctrl)
{
	return false;
}

void fetch_BLAI_data_route(struct blai_net_info_t *net, struct cpu_inst_layer_t *l, struct PSRAM_ctrl *ctrl, int l_current)
{
	abort();
}

void fetch_BLAI_data_general(struct blai_net_info_t *net, struct cpu_inst_layer_t *l, struct PSRAM_ctrl *ctrl, int l_current)
{
	abort();
}

void Load_NPU_weights(struct cpu_inst_layer_t *l, fixed_point_t *DATA_buf,
		      fixed_point_t *weight_buf, int *bias_buf, bool use_tflite)
{
	abort();
}
