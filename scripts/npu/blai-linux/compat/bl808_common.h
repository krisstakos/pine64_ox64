/* Linux user-space stand-ins for the BL808 SDK/FreeRTOS bits blai_nn uses. */
#ifndef BLAI_LINUX_COMPAT_H
#define BLAI_LINUX_COMPAT_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern int blai_linux_verbose;
#define BL_LOGI(...) do { if (blai_linux_verbose) printf(__VA_ARGS__); } while (0)
#define BL_LOGD(...) do { if (blai_linux_verbose > 1) printf(__VA_ARGS__); } while (0)
#define BL_LOGE(...) do { if (blai_linux_verbose) fprintf(stderr, __VA_ARGS__); } while (0)
#define BLAI_MALLOC(n) malloc(n)
#define BLAI_FREE(p) free(p)
#define BL_MallocDMA(id, n) malloc(n)
#define BL_FreeDMA(p) free(p)
#define CHECK_PARAM(x) ((void)0)

/* The NPU buffer is synced by the driver at start/resume/wait. */
static inline void csi_dcache_clean_range(void *a, int32_t n) { (void)a; (void)n; }
static inline void csi_dcache_invalid_range(void *a, int32_t n) { (void)a; (void)n; }

typedef uint32_t TickType_t;	/* milliseconds */
static inline TickType_t xTaskGetTickCount(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static inline void vTaskDelay(TickType_t ms)
{
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}
#endif
