#include <stddef.h>
void *npu_hal_open(size_t *size);
void *npu_hal_alloc(size_t n);
void npu_hal_reserve(size_t n);
extern unsigned long npu_segments;
