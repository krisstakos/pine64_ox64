// SPDX-License-Identifier: Apache-2.0

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/net_pkt_filter.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/sys_io.h>

#include "ap.h"
#include "bflb_wifi_scan.h"
#include "coex_shm.h"
#include "trace.h"

#define ETH_HEADER_SIZE	14

static struct net_if *wifi_iface;
static struct net_mgmt_event_callback wifi_events;
/* The receive filter invokes its tests under the filter list lock. */
static uint8_t rx_frame[ROUND_UP(FRAME_MAX, 4)] __noinit;
NET_BUF_POOL_FIXED_DEFINE(frame_pool, SLOT_COUNT, ROUND_UP(FRAME_MAX, 4), 0, NULL);

static uint32_t shm_read(uint32_t offset)
{
	return sys_read32(SHM_BASE + offset);
}

static void shm_write(uint32_t offset, uint32_t value)
{
	sys_write32(value, SHM_BASE + offset);
}

static void publish_rx(struct net_pkt *pkt, size_t length)
{
	uint32_t head = shm_read(M2D_HEAD);
	uint32_t slot = M2D_SLOTS + (head % SLOT_COUNT) * SLOT_SIZE;

	if (head - shm_read(M2D_TAIL) >= SLOT_COUNT || length > FRAME_MAX ||
	    net_pkt_read(pkt, rx_frame, length)) {
		return;
	}

	for (size_t offset = 0; offset < length; offset += 4) {
		uint32_t word = 0;

		memcpy(&word, rx_frame + offset, MIN(length - offset, 4));
		shm_write(slot + 4 + offset, word);
	}
	shm_write(slot, length);
	barrier_dmem_fence_full();
	shm_write(M2D_HEAD, head + 1);
}

static bool redirect_rx(struct npf_test *test, struct net_pkt *pkt)
{
	struct net_pkt_cursor cursor;
	uint8_t header[ETH_HEADER_SIZE];
	size_t length = net_pkt_get_len(pkt);
	bool redirected = false;

	ARG_UNUSED(test);

	if (net_pkt_iface(pkt) != wifi_iface || !shm_read(HOST_UP) ||
	    !shm_read(LINK_UP) || length < sizeof(header)) {
		return false;
	}

	net_pkt_cursor_backup(pkt, &cursor);
	if (!net_pkt_read(pkt, header, sizeof(header)) &&
	    sys_get_be16(header + 12) != NET_ETH_PTYPE_EAPOL) {
		net_pkt_cursor_restore(pkt, &cursor);
		publish_rx(pkt, length);
		redirected = true;
	}
	net_pkt_cursor_restore(pkt, &cursor);
	return redirected;
}

static struct {
	struct npf_test test;
} redirect = { .test.fn = redirect_rx };
static NPF_RULE(redirect_to_linux, NET_DROP, redirect);

static void send_frame(uint32_t slot, size_t length)
{
	struct net_pkt *pkt;
	struct net_buf *buf;
	uint8_t *frame;

	if (length < ETH_HEADER_SIZE || length > FRAME_MAX) {
		return;
	}

	buf = net_buf_alloc(&frame_pool, K_NO_WAIT);
	if (!buf) {
		return;
	}
	frame = net_buf_add(buf, length);
	for (size_t offset = 0; offset < length; offset += 4) {
		uint32_t word = shm_read(slot + 4 + offset);

		memcpy(frame + offset, &word, MIN(length - offset, 4));
	}
	if (sys_get_be16(frame + 12) == NET_ETH_PTYPE_EAPOL) {
		net_buf_unref(buf);
		return;
	}

	if (coex_ap_running()) {
		coex_ap_tx(frame, length);
		net_buf_unref(buf);
		return;
	}

	pkt = net_pkt_alloc_on_iface(wifi_iface, K_NO_WAIT);
	if (!pkt) {
		net_buf_unref(buf);
		return;
	}

	/* Linux supplied the complete L2 header. Use Zephyr's raw TX path. */
	net_pkt_set_family(pkt, NET_AF_PACKET);
	net_pkt_frag_add(pkt, buf);
	net_pkt_cursor_init(pkt);
	net_if_try_queue_tx(wifi_iface, pkt, K_NO_WAIT);
}

static void drain_tx(void)
{
	uint32_t head = shm_read(D2M_HEAD);
	uint32_t tail = shm_read(D2M_TAIL);

	if (head - tail > SLOT_COUNT) {
		return;
	}
	barrier_dmem_fence_full();
	while (tail != head) {
		uint32_t slot = D2M_SLOTS + (tail % SLOT_COUNT) * SLOT_SIZE;

		if (shm_read(HOST_UP) && shm_read(LINK_UP)) {
			send_frame(slot, shm_read(slot));
		}
		barrier_dmem_fence_full();
		shm_write(D2M_TAIL, ++tail);
	}
}

/*
 * Control state is shared by the bridge and Zephyr's network management thread.
 * Never call net_mgmt() while holding control_lock.
 */
static struct k_spinlock control_lock;
static uint32_t control_seq;
static uint32_t control_op;
static int64_t control_deadline;
static uint8_t scan_entries[BFLB_SCAN_AP_MAX][SCAN_ENTRY_SIZE] __noinit;
static uint32_t scan_count;
static uint32_t scan_sent;
static int scan_status;
static bool scan_ready;
static bool connect_status_pending;

static void shm_copy_to(uint32_t offset, const void *src, size_t length)
{
	for (size_t i = 0; i < length; i += 4) {
		uint32_t word = 0;

		memcpy(&word, (const uint8_t *)src + i, MIN(length - i, 4));
		shm_write(offset + i, word);
	}
}

static void shm_copy_from(void *dest, uint32_t offset, size_t length)
{
	for (size_t i = 0; i < length; i += 4) {
		uint32_t word = shm_read(offset + i);

		memcpy((uint8_t *)dest + i, &word, MIN(length - i, 4));
	}
}

static void complete_command(int status)
{
	ox64_trace(TR_BRIDGE_DONE, control_op, status);
	shm_write(DONE_STATUS, status);
	barrier_dmem_fence_full();
	shm_write(DONE_SEQ, control_seq);
	control_op = 0;
}

static void format_bss(uint8_t *entry, const struct bflb_scan_ap *ap)
{
	size_t len = ap->rsn_ie_len + ap->wpa_ie_len + ap->rsnxe_len;
	uint8_t *ies = entry + SCAN_IES;

	BUILD_ASSERT(BFLB_SCAN_RSN_IE_MAX + BFLB_SCAN_WPA_IE_MAX + BFLB_SCAN_RSNXE_MAX
		     <= SCAN_IES_MAX);
	memset(entry, 0, SCAN_ENTRY_SIZE);
	sys_put_le32(control_seq, entry + SCAN_SEQ);
	entry[SCAN_SSID_LEN] = ap->ssid_len;
	entry[SCAN_CHANNEL] = ap->channel;
	entry[SCAN_RSSI] = ap->rssi;
	entry[SCAN_IE_LEN] = len;
	memcpy(entry + SCAN_BSSID, ap->bssid, sizeof(ap->bssid));
	sys_put_le16(ap->caps, entry + SCAN_CAPS);
	sys_put_le16(ap->beacon_interval, entry + SCAN_BEACON);
	memcpy(entry + SCAN_SSID, ap->ssid, ap->ssid_len);
	memcpy(ies, ap->rsn_ie, ap->rsn_ie_len);
	ies += ap->rsn_ie_len;
	memcpy(ies, ap->wpa_ie, ap->wpa_ie_len);
	ies += ap->wpa_ie_len;
	memcpy(ies, ap->rsnxe, ap->rsnxe_len);
}

static void scan_result(struct net_if *iface, int status, struct wifi_scan_result *result)
{
	k_spinlock_key_t key;

	/* The final callback runs with the driver's scan cache still intact. */
	if (iface != wifi_iface || result) {
		return;
	}

	key = k_spin_lock(&control_lock);
	if (control_op == COEX_OP_SCAN) {
		scan_status = status;
		scan_count = status ? 0 : bflb_wifi_scan_count();
		for (uint32_t i = 0; i < scan_count; i++) {
			format_bss(scan_entries[i], bflb_wifi_scan_entry(i));
		}
		scan_ready = true;
	}
	k_spin_unlock(&control_lock, key);
}

static void publish_scan(void)
{
	k_spinlock_key_t key = k_spin_lock(&control_lock);
	uint32_t head = shm_read(SCAN_HEAD);
	uint32_t tail = shm_read(SCAN_TAIL);

	if (scan_ready) {
		while (scan_sent < scan_count && head - tail < SCAN_SLOTS) {
			uint32_t slot = SCAN_RESULTS + (head % SCAN_SLOTS) * SCAN_ENTRY_SIZE;

			shm_copy_to(slot, scan_entries[scan_sent++], SCAN_ENTRY_SIZE);
			barrier_dmem_fence_full();
			shm_write(SCAN_HEAD, ++head);
		}
		if (scan_count == scan_sent) {
			scan_ready = false;
			complete_command(scan_status);
		}
	}
	k_spin_unlock(&control_lock, key);
}

static void wifi_event(struct net_mgmt_event_callback *callback, uint64_t event,
		       struct net_if *iface)
{
	const struct wifi_status *status = callback->info;
	k_spinlock_key_t key;

	if (iface != wifi_iface) {
		return;
	}

	ox64_trace(TR_NET_EVENT, event == NET_EVENT_WIFI_CONNECT_RESULT ? 1 : 2,
		   status ? status->status : -EIO);
	key = k_spin_lock(&control_lock);
	if (event == NET_EVENT_WIFI_CONNECT_RESULT && control_op == COEX_OP_CONNECT) {
		if (status && !status->status) {
			connect_status_pending = true;
		} else {
			complete_command(status ? status->status : -EIO);
		}
	} else if (event == NET_EVENT_WIFI_DISCONNECT_RESULT) {
		shm_write(LINK_UP, 0);
		connect_status_pending = false;
		if (control_op == COEX_OP_DISCONNECT) {
			complete_command(0);
		} else if (control_op == COEX_OP_CONNECT) {
			complete_command(-ENOTCONN);
		}
	}
	k_spin_unlock(&control_lock, key);
}

/*
 * Finish each command shortly before Linux gives up on it (scan 12 s,
 * connect 23 s, disconnect 4 s in bflb_coex_net), so the mailbox is free
 * again when Linux sends its next command.
 */
static int64_t command_timeout_ms(uint32_t op)
{
	switch (op) {
	case COEX_OP_SCAN:
		return 11000;
	case COEX_OP_CONNECT:
		return 22000;
	case COEX_OP_DISCONNECT:
		return 3500;
	default:
		return 7500;
	}
}

/*
 * Zephyr does not always report an outcome for a command. Without a
 * deadline the command stays pending, every later command waits behind it
 * unacknowledged and Linux reports EBUSY until the radio restarts.
 */
static void expire_command(void)
{
	k_spinlock_key_t key = k_spin_lock(&control_lock);

	if (control_op && k_uptime_get() >= control_deadline) {
		connect_status_pending = false;
		scan_ready = false;
		complete_command(-ETIMEDOUT);
	}
	k_spin_unlock(&control_lock, key);
}

static void finish_connect(void)
{
	struct wifi_iface_status info = {0};
	uint8_t entry[SCAN_ENTRY_SIZE] = {0};
	k_spinlock_key_t key = k_spin_lock(&control_lock);
	int ret;

	if (!connect_status_pending) {
		k_spin_unlock(&control_lock, key);
		return;
	}
	k_spin_unlock(&control_lock, key);

	ret = net_mgmt(NET_REQUEST_WIFI_IFACE_STATUS, wifi_iface, &info, sizeof(info));
	ox64_trace(TR_FINISH_CONNECT, info.state, ret);
	key = k_spin_lock(&control_lock);
	if (connect_status_pending) {
		connect_status_pending = false;
		if (!ret && info.state != WIFI_STATE_COMPLETED) {
			ret = -ENOTCONN;
		}
		if (!ret) {
			for (uint8_t i = 0; i < bflb_wifi_scan_count(); i++) {
				const struct bflb_scan_ap *ap = bflb_wifi_scan_entry(i);

				if (!memcmp(ap->bssid, info.bssid, sizeof(info.bssid))) {
					format_bss(entry, ap);
					break;
				}
			}
			shm_copy_to(LINK_BSS, entry, sizeof(entry));
			shm_copy_to(LINK_BSSID, info.bssid, sizeof(info.bssid));
			shm_write(LINK_CHANNEL, info.channel);
			shm_write(LINK_RSSI, info.rssi);
			barrier_dmem_fence_full();
			shm_write(LINK_UP, 1);
		}
		complete_command(ret);
	}
	k_spin_unlock(&control_lock, key);
}

static int connect_wifi(void)
{
	struct wifi_connect_req_params params = {
		.band = WIFI_FREQ_BAND_2_4_GHZ,
		.mfp = WIFI_MFP_DISABLE,
		.timeout = 20,
	};
	uint8_t ssid[COEX_SSID_MAX];
	uint8_t credential[COEX_CRED_MAX + 1];
	uint32_t security = shm_read(CMD_SECURITY);
	uint32_t channel = shm_read(CMD_CHANNEL);
	uint32_t ssid_len = shm_read(CMD_SSID_LEN);
	uint32_t credential_len = shm_read(CMD_CRED_LEN);
	int ret = -EINVAL;

	if (credential_len <= COEX_CRED_MAX) {
		shm_copy_from(credential, CMD_CRED, credential_len);
		credential[credential_len] = 0;
	}
	shm_write(CMD_CRED_LEN, 0);
	for (size_t i = 0; i < COEX_CRED_MAX; i += 4) {
		shm_write(CMD_CRED + i, 0);
	}

	if (!ssid_len || ssid_len > sizeof(ssid) || channel > 14) {
		goto ack;
	}

	/* Snapshot the whole request before releasing the mailbox. */
	shm_copy_from(ssid, CMD_SSID, ssid_len);
	shm_copy_from(params.bssid, CMD_BSSID, sizeof(params.bssid));
	params.ssid = ssid;
	params.ssid_length = ssid_len;
	params.channel = channel ? channel : WIFI_CHANNEL_ANY;

	switch (security) {
	case COEX_OPEN:
		if (credential_len) {
			goto ack;
		}
		params.security = WIFI_SECURITY_TYPE_NONE;
		break;
	case COEX_WPA2_PSK:
		if (credential_len != COEX_PMK_LEN) {
			goto ack;
		}
		params.security = WIFI_SECURITY_TYPE_PSK;
		params.psk = credential;
		params.psk_length = credential_len;
		params.psk_is_pbkdf2 = true;
		break;
	case COEX_WPA3_SAE:
		if (credential_len < COEX_SAE_MIN || credential_len > COEX_CRED_MAX ||
		    memchr(credential, 0, credential_len)) {
			goto ack;
		}
		params.security = WIFI_SECURITY_TYPE_SAE_HNP;
		params.mfp = WIFI_MFP_REQUIRED;
		params.sae_password = credential;
		params.sae_password_length = credential_len;
		break;
	default:
		goto ack;
	}
	ret = 0;

ack:
	barrier_dmem_fence_full();
	shm_write(CMD_ACK, control_seq);

	if (ret == 0) {
		ret = coex_ap_restore_station();
		if (ret == 0) {
			ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, wifi_iface, &params, sizeof(params));
		}
	}
	for (size_t i = 0; i < sizeof(credential); i++) {
		((volatile uint8_t *)credential)[i] = 0;
	}
	return ret;
}

static int ap_command(uint32_t op, uint32_t seq)
{
	uint8_t ssid[COEX_SSID_MAX];
	uint8_t mac[6];
	uint32_t len = shm_read(CMD_SSID_LEN);
	uint32_t channel = shm_read(CMD_CHANNEL);
	uint32_t power = shm_read(CMD_AP_POWER);
	uint32_t timing = shm_read(CMD_AP_TIMING);
	uint32_t security = shm_read(CMD_SECURITY);
	int ret;

	if (op == COEX_OP_START_AP && len <= sizeof(ssid)) {
		shm_copy_from(ssid, CMD_SSID, len);
	}
	if (op == COEX_OP_DEL_AP_STA) {
		shm_copy_from(mac, CMD_BSSID, sizeof(mac));
	}
	barrier_dmem_fence_full();
	shm_write(CMD_ACK, seq);

	switch (op) {
	case COEX_OP_START_AP:
		if (security != COEX_OPEN || len > sizeof(ssid) || channel > 13 ||
		    power > 20 || timing >> 24) {
			return -EINVAL;
		}
		ret = coex_ap_start(ssid, len, channel, power, timing & UINT16_MAX, timing >> 16);
		if (!ret) {
			shm_write(LINK_CHANNEL, channel);
			barrier_dmem_fence_full();
			shm_write(LINK_UP, 1);
		}
		return ret;
	case COEX_OP_STOP_AP:
		ret = coex_ap_stop();
		if (!coex_ap_running()) {
			shm_write(LINK_UP, 0);
		}
		return ret;
	case COEX_OP_DEL_AP_STA:
		return coex_ap_delete_station(mac);
	default:
		return -EINVAL;
	}
}

static void handle_command(void)
{
	struct wifi_scan_params scan = {0};
	uint32_t seq = shm_read(CMD_SEQ);
	k_spinlock_key_t key;
	uint32_t op;
	int ret;

	if (seq == shm_read(CMD_ACK)) {
		return;
	}
	barrier_dmem_fence_full();
	op = shm_read(CMD_OP);
	key = k_spin_lock(&control_lock);
	/*
	 * Leave the mailbox pending while a scan finishes. Disconnect can
	 * supersede a pending connection when userspace cancels it.
	 */
	if (control_op && !(control_op == COEX_OP_CONNECT && op == COEX_OP_DISCONNECT)) {
		k_spin_unlock(&control_lock, key);
		return;
	}
	ox64_trace(TR_BRIDGE_CMD, op, seq);
	control_seq = seq;
	control_op = op;
	control_deadline = k_uptime_get() + command_timeout_ms(op);
	connect_status_pending = false;
	scan_count = 0;
	scan_sent = 0;
	scan_ready = false;
	k_spin_unlock(&control_lock, key);

	if (op == COEX_OP_CONNECT) {
		ret = connect_wifi();
	} else if (op == COEX_OP_START_AP || op == COEX_OP_STOP_AP || op == COEX_OP_DEL_AP_STA) {
		ret = ap_command(op, seq);
	} else {
		shm_write(CMD_ACK, seq);
		if (op == COEX_OP_SCAN) {
			ret = coex_ap_restore_station();
			if (ret == 0) {
				ret = bflb_wifi_scan(net_if_get_device(wifi_iface), wifi_iface, &scan,
						    scan_result);
			}
		} else if (op == COEX_OP_DISCONNECT) {
			ret = net_mgmt(NET_REQUEST_WIFI_DISCONNECT, wifi_iface, NULL, 0);
		} else {
			ret = -EINVAL;
		}
	}

	key = k_spin_lock(&control_lock);
	if (control_op && (ret || op == COEX_OP_START_AP || op == COEX_OP_STOP_AP ||
			   op == COEX_OP_DEL_AP_STA)) {
		if (op == COEX_OP_DISCONNECT && ret == -ENOTCONN) {
			shm_write(LINK_UP, 0);
			ret = 0;
		}
		complete_command(ret);
	}
	k_spin_unlock(&control_lock, key);
}

static void bridge_run(void *arg1, void *arg2, void *arg3)
{
	const struct net_linkaddr *address;
	uint32_t generation = shm_read(GENERATION) + 1;
	uint32_t mac[2] = {0};

	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	shm_write(MAGIC, 0);
	wifi_iface = net_if_get_first_wifi();
	if (!wifi_iface) {
		return;
	}
	address = net_if_get_link_addr(wifi_iface);
	if (address->len != 6) {
		return;
	}
	memcpy(mac, address->addr, address->len);
	shm_write(VERSION, SHM_VERSION);
	shm_write(GENERATION, generation);
	shm_write(HOST_UP, 0);
	shm_write(LINK_UP, 0);
	shm_write(MAC, mac[0]);
	shm_write(MAC + 4, mac[1]);
	shm_write(D2M_HEAD, 0);
	shm_write(D2M_TAIL, 0);
	shm_write(M2D_HEAD, 0);
	shm_write(M2D_TAIL, 0);
	for (uint32_t offset = CMD_SEQ; offset <= SCAN_TAIL; offset += 4) {
		shm_write(offset, 0);
	}
	for (uint32_t offset = CMD_OP; offset < CMD_CRED + COEX_CRED_MAX; offset += 4) {
		shm_write(offset, 0);
	}
	for (uint32_t offset = AP_STA_SEQ; offset < AP_STA_TABLE + AP_STA_COUNT * AP_STA_SIZE;
	     offset += 4) {
		shm_write(offset, 0);
	}
	/* Keep EAPOL and frames outside the active bridge on Zephyr's RX path. */
	npf_append_recv_rule(&npf_default_ok);
	npf_insert_recv_rule(&redirect_to_linux);
	net_mgmt_init_event_callback(&wifi_events, wifi_event,
				     NET_EVENT_WIFI_CONNECT_RESULT |
				     NET_EVENT_WIFI_DISCONNECT_RESULT);
	net_mgmt_add_event_callback(&wifi_events);
	barrier_dmem_fence_full();
	shm_write(MAGIC, SHM_MAGIC);

	for (;;) {
		handle_command();
		finish_connect();
		publish_scan();
		expire_command();
		drain_tx();
		k_sleep(K_MSEC(shm_read(HOST_UP) ? 2 : 20));
	}
}

K_THREAD_DEFINE(coex_bridge, 4096, bridge_run, NULL, NULL, NULL, 8, 0, 100);
