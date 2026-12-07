// SPDX-License-Identifier: Apache-2.0
/*
 * Diagnostic event ring for the coexistence firmware. Linux finds it by
 * the "OXTR" magic word (address from zephyr.elf: ox64_trace_ring) and
 * reads it through the uncached alias with /dev/mem.
 *
 * Known problem: some entries never become visible to Linux, which then
 * reads whatever the memory held before, so the M0 seems to cache these
 * writes after all. Expect gaps in a dump.
 */

#include <zephyr/kernel.h>
#include <zephyr/net/wifi.h>
#include "bflb_wifi.h"
#include "bflb_wifi_ipc.h"
#include "trace.h"

#define TRACE_ENTRIES 256
#define TRACE_MAGIC 0x5254584fU /* "OXTR" */

struct trace_entry {
	uint32_t ms;
	uint16_t event;
	uint16_t a;
	uint32_t b;
};

struct trace_ring {
	uint32_t magic;
	uint32_t count;
	struct trace_entry entry[TRACE_ENTRIES];
};

struct trace_ring ox64_trace_ring;
static struct k_spinlock trace_lock;

static volatile struct trace_ring *ring(void)
{
	uintptr_t addr = (uintptr_t)&ox64_trace_ring;

	/* 0x6xxxxxxx is the cached alias of 0x2xxxxxxx. */
	if ((addr & 0xf0000000U) == 0x60000000U) {
		addr -= 0x40000000U;
	}
	return (volatile struct trace_ring *)addr;
}

void ox64_trace(uint16_t event, uint16_t a, uint32_t b)
{
	volatile struct trace_ring *r = ring();
	k_spinlock_key_t key = k_spin_lock(&trace_lock);
	uint32_t n = r->count;
	volatile struct trace_entry *e = &r->entry[n % TRACE_ENTRIES];

	if (r->magic != TRACE_MAGIC) {
		r->magic = TRACE_MAGIC;
	}
	e->ms = k_uptime_get_32();
	e->event = event;
	e->a = a;
	e->b = b;
	r->count = n + 1;
	k_spin_unlock(&trace_lock, key);
}

/* Wrapped Wi-Fi driver entry points (cross-file calls only). */

void __real_bflb_wifi_post_event(int code, int value);
void __wrap_bflb_wifi_post_event(int code, int value)
{
	ox64_trace(TR_POST_EVENT, code, value);
	__real_bflb_wifi_post_event(code, value);
}

int __real_bflb_wifi_connect_req(struct bflb_wifi_dev *d, const struct bflb_wifi_connect_params *p);
int __wrap_bflb_wifi_connect_req(struct bflb_wifi_dev *d, const struct bflb_wifi_connect_params *p)
{
	int ret;

	ox64_trace(TR_CONNECT_REQ, 0, d->vif_idx | d->sta_idx << 8);
	ret = __real_bflb_wifi_connect_req(d, p);
	ox64_trace(TR_CONNECT_REQ, 1, ret);
	return ret;
}

int __real_bflb_wifi_disconnect_req(struct bflb_wifi_dev *d);
int __wrap_bflb_wifi_disconnect_req(struct bflb_wifi_dev *d)
{
	int ret;

	ox64_trace(TR_DISCONNECT_REQ, 0, d->vif_idx | d->sta_idx << 8);
	ret = __real_bflb_wifi_disconnect_req(d);
	ox64_trace(TR_DISCONNECT_REQ, 1, ret);
	return ret;
}

int __real_bflb_wifi_ipc_send_cmd(struct bflb_wifi_dev *d, uint16_t msg_id, uint16_t cfm_id,
				  const void *params, uint32_t params_len, void *cfm_out,
				  uint32_t cfm_len);
int __wrap_bflb_wifi_ipc_send_cmd(struct bflb_wifi_dev *d, uint16_t msg_id, uint16_t cfm_id,
				  const void *params, uint32_t params_len, void *cfm_out,
				  uint32_t cfm_len)
{
	int ret = __real_bflb_wifi_ipc_send_cmd(d, msg_id, cfm_id, params, params_len, cfm_out,
						cfm_len);
	uint32_t first = 0;

	if (cfm_out != NULL && cfm_len >= 1) {
		first = *(const uint8_t *)cfm_out;
	}
	ox64_trace(TR_IPC_CMD, msg_id, (uint16_t)ret | first << 16);
	return ret;
}

int __real_bl_wifi_set_sta_key_internal(uint8_t vif_idx, uint8_t sta_idx, int alg, int key_idx,
					int set_tx, uint8_t *seq, size_t seq_len, uint8_t *key,
					size_t key_len, bool pairwise);
int __wrap_bl_wifi_set_sta_key_internal(uint8_t vif_idx, uint8_t sta_idx, int alg, int key_idx,
					int set_tx, uint8_t *seq, size_t seq_len, uint8_t *key,
					size_t key_len, bool pairwise)
{
	int ret = __real_bl_wifi_set_sta_key_internal(vif_idx, sta_idx, alg, key_idx, set_tx, seq,
						      seq_len, key, key_len, pairwise);

	ox64_trace(TR_SET_KEY, vif_idx | sta_idx << 8,
		   pairwise | (key_idx & 0xff) << 8 | (uint32_t)(ret & 0xffff) << 16);
	return ret;
}

int __real_bflb_wifi_wait_eapol_tx_done(k_timeout_t timeout);
int __wrap_bflb_wifi_wait_eapol_tx_done(k_timeout_t timeout)
{
	int ret = __real_bflb_wifi_wait_eapol_tx_done(timeout);

	ox64_trace(TR_EAPOL_TX_WAIT, 0, ret);
	return ret;
}

void __real_bflb_wifi_eapol_input(const uint8_t *src, const uint8_t *buf, uint32_t len);
void __wrap_bflb_wifi_eapol_input(const uint8_t *src, const uint8_t *buf, uint32_t len)
{
	/* EAPOL header (4) + descriptor type (1), then key info. */
	uint32_t info = len >= 7 ? (buf[5] << 8 | buf[6]) : 0;

	ox64_trace(TR_EAPOL_RX, len, info);
	__real_bflb_wifi_eapol_input(src, buf, len);
}

struct wpa_supplicant;
void __real_wpa_supplicant_set_state(struct wpa_supplicant *wpa_s, int state);
void __wrap_wpa_supplicant_set_state(struct wpa_supplicant *wpa_s, int state)
{
	ox64_trace(TR_SUPP_STATE, state, 0);
	__real_wpa_supplicant_set_state(wpa_s, state);
}

#define TX_DESC_COUNT 4 /* NX_TXDESC_CNT0 */
#define TX_STATUS_DONE BIT(31)
#define TX_STATUS_MARK 0x1U /* completed before this frame */
extern volatile uint32_t bflb_wifi_tx_status[TX_DESC_COUNT];

/* Records each EAPOL frame and the status the MAC reports for it, which
 * tells whether the AP acknowledged the frame. Completed descriptors are
 * marked first, so a descriptor that completes during the call stands out.
 */
int __real_bflb_wifi_tx_eth(const uint8_t *frame, uint16_t len, uint8_t vif_idx, uint8_t sta_idx);
int __wrap_bflb_wifi_tx_eth(const uint8_t *frame, uint16_t len, uint8_t vif_idx, uint8_t sta_idx)
{
	bool eapol = len >= 21 && frame[12] == 0x88 && frame[13] == 0x8e;
	uint32_t before[TX_DESC_COUNT];
	int ret;

	if (!eapol) {
		return __real_bflb_wifi_tx_eth(frame, len, vif_idx, sta_idx);
	}
	for (int i = 0; i < TX_DESC_COUNT; i++) {
		if (bflb_wifi_tx_status[i] & TX_STATUS_DONE) {
			bflb_wifi_tx_status[i] = TX_STATUS_MARK;
		}
		before[i] = bflb_wifi_tx_status[i];
	}
	ret = __real_bflb_wifi_tx_eth(frame, len, vif_idx, sta_idx);
	/* Ethernet header (14), EAPOL header (4), descriptor type (1), key info. */
	ox64_trace(TR_EAPOL_TX, frame[19] << 8 | frame[20],
		   vif_idx | sta_idx << 8 | (uint32_t)(ret & 0xffff) << 16);
	for (int i = 0; i < TX_DESC_COUNT; i++) {
		uint32_t now = bflb_wifi_tx_status[i];

		if (now != before[i] || (now & TX_STATUS_DONE && before[i] != TX_STATUS_MARK)) {
			ox64_trace(TR_TX_STATUS, i, now);
		}
	}
	return ret;
}
