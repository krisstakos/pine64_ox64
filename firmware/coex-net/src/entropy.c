// SPDX-License-Identifier: Apache-2.0

#include <string.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/sys_io.h>

#include "coex_shm.h"

K_MUTEX_DEFINE(entropy_lock);

static int coex_get_entropy(const struct device *dev, uint8_t *buffer, uint16_t len)
{
	uint32_t seq;
	int ret = 0;

	ARG_UNUSED(dev);

	if (k_is_in_isr() || k_is_pre_kernel()) {
		return -EWOULDBLOCK;
	}

	k_mutex_lock(&entropy_lock, K_FOREVER);
	seq = sys_read32(SHM_BASE + ENTROPY_SEQ);
	while (len) {
		int64_t deadline = k_uptime_get() + 2000;
		uint16_t count = MIN(len, ENTROPY_LEN);

		sys_write32(++seq, SHM_BASE + ENTROPY_SEQ);
		while (sys_read32(SHM_BASE + ENTROPY_ACK) != seq) {
			if (k_uptime_get() >= deadline) {
				ret = -ETIMEDOUT;
				goto out;
			}
			k_sleep(K_MSEC(1));
		}

		barrier_dmem_fence_full();
		for (uint16_t pos = 0; pos < ENTROPY_LEN; pos += sizeof(uint32_t)) {
			uintptr_t addr = SHM_BASE + ENTROPY_DATA + pos;

			if (pos < count) {
				uint32_t word = sys_read32(addr);

				memcpy(buffer + pos, &word, MIN(count - pos, sizeof(word)));
			}
			sys_write32(0, addr);
		}
		barrier_dmem_fence_full();
		buffer += count;
		len -= count;
	}

out:
	k_mutex_unlock(&entropy_lock);
	return ret;
}

static DEVICE_API(entropy, coex_entropy_api) = {
	.get_entropy = coex_get_entropy,
};

DEVICE_DT_DEFINE(DT_NODELABEL(coex_entropy), NULL, NULL, NULL, NULL,
		 POST_KERNEL, CONFIG_ENTROPY_INIT_PRIORITY, &coex_entropy_api);
