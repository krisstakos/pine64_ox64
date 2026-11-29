#ifndef BL_NPU_H
#define BL_NPU_H
#include <stdint.h>
/* The SDK's NPU HAL (bl_npu.c), implemented over bflb-npu debugfs. */
void bl_npu_init(void);
void bl_npu_clk_en(int en);
void bl_npu_ack_irq(void);
void bl_npu_layer_setup(uint8_t *inst, uint8_t *weight, uint8_t *bias);
void bl_npu_set_input_buffer(uint8_t *buffer, uint32_t seg_size);
void bl_npu_set_net_param(uint8_t unsigned_input, uint8_t relu_n, uint8_t is_tflite);
void bl_npu_reset_unsign(void);
void bl_npu_start(void);
void bl_npu_stop(void);
int bl_npu_wait(void);
#endif
