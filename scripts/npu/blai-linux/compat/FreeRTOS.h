#include "bl808_common.h"
/* Only blai_inst_npu.c uses semaphores: a counting one the NPU interrupt
 * gives, and a mutex around NPU use. Taking the first waits for the NPU
 * interrupt through the bflb-npu driver. */
typedef long SemaphoreHandle_t;
typedef long BaseType_t;
#define pdTRUE 1
#define pdFALSE 0
#define portMAX_DELAY 0xffffffffu
#define BLAI_SEM_INTR 1
#define BLAI_SEM_EXEC 2
int bl_npu_wait(void);
#define xSemaphoreCreateCounting(max, init) BLAI_SEM_INTR
#define xSemaphoreCreateMutex() BLAI_SEM_EXEC
#define vSemaphoreDelete(s) ((void)(s))
#define xSemaphoreTake(s, t) ((s) == BLAI_SEM_INTR ? (bl_npu_wait(), pdTRUE) : pdTRUE)
#define xSemaphoreGive(s) ((void)(s))
#define xSemaphoreGiveFromISR(s, w) ((void)(s), (void)(w))
#define Interrupt_Handler_Register(irq, fn) ((void)(fn))
#define System_NVIC_SetPriority(irq, a, b) do { } while (0)
#define CPU_Interrupt_Enable(irq) do { } while (0)
#define CNN_IRQn 0
