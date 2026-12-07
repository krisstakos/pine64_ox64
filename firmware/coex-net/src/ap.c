// SPDX-License-Identifier: Apache-2.0

#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/sys/barrier.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/sys_io.h>
#include "bflb_wifi_ipc.h"
#include <bl60x_fw_api.h>
#include <lmac_mac.h>
#include <lmac_msg.h>

#include "ap.h"
#include "coex_shm.h"
#include "trace.h"

#define AP_OPEN_FLAGS BIT(3)

static struct k_spinlock station_lock;
static uint8_t stations[AP_STA_COUNT][AP_STA_SIZE];
static bool accepting_stations;
static bool ap_running;
static bool ap_vif;
static bool vif_missing;
static uint8_t bcmc_idx;
static uint32_t station_seq;

static void publish_stations(void)
{
	sys_write32(++station_seq, SHM_BASE + AP_STA_SEQ);
	barrier_dmem_fence_full();
	for (size_t i = 0; i < AP_STA_COUNT; i++) {
		for (size_t j = 0; j < AP_STA_SIZE; j += 4) {
			sys_write32(sys_get_le32(stations[i] + j),
				    SHM_BASE + AP_STA_TABLE + i * AP_STA_SIZE + j);
		}
	}
	barrier_dmem_fence_full();
	sys_write32(++station_seq, SHM_BASE + AP_STA_SEQ);
}

static void set_station_tracking(bool enabled)
{
	k_spinlock_key_t key = k_spin_lock(&station_lock);

	accepting_stations = enabled;
	memset(stations, 0, sizeof(stations));
	publish_stations();
	k_spin_unlock(&station_lock, key);
}

void __real_bflb_wifi_handle_e2a_msg(struct bflb_wifi_dev *d, uint16_t id,
				    const void *payload, uint32_t len);
void __wrap_bflb_wifi_handle_e2a_msg(struct bflb_wifi_dev *d, uint16_t id,
				    const void *payload, uint32_t len)
{
	/* Leave out the periodic MAC indications, they would flush the ring. */
	if (id != MM_PRIMARY_TBTT_IND && id != MM_SECONDARY_TBTT_IND && id != MM_RSSI_STATUS_IND &&
	    id != MM_CHANNEL_SWITCH_IND && id != MM_CHANNEL_PRE_SWITCH_IND && id != MM_TRAFFIC_REQ_IND) {
		ox64_trace(TR_E2A, id, len >= 4 ? sys_get_le32(payload) : 0);
	}
	if (id == APM_STA_ADD_IND || id == APM_STA_DEL_IND) {
		const struct apm_sta_add_ind *add = payload;
		const struct apm_sta_del_ind *del = payload;
		k_spinlock_key_t key = k_spin_lock(&station_lock);

		if (accepting_stations && id == APM_STA_ADD_IND &&
		    len > offsetof(struct apm_sta_add_ind, rssi) &&
		    add->vif_idx == d->vif_idx && add->sta_idx < AP_STA_COUNT) {
			uint8_t *sta = stations[add->sta_idx];

			memcpy(sta, add->sta_addr.array, 6);
			sta[AP_STA_RSSI] = add->rssi;
			sta[AP_STA_VALID] = 1;
			publish_stations();
		} else if (accepting_stations && id == APM_STA_DEL_IND &&
			   len > offsetof(struct apm_sta_del_ind, sta_idx) &&
			   del->sta_idx < AP_STA_COUNT) {
			memset(stations[del->sta_idx], 0, AP_STA_SIZE);
			publish_stations();
		}
		k_spin_unlock(&station_lock, key);
		return;
	}

	__real_bflb_wifi_handle_e2a_msg(d, id, payload, len);
}

static int switch_vif(bool ap)
{
	struct bflb_wifi_dev *d = &bflb_wifi;
	struct mm_remove_if_req remove = {.inst_nbr = d->vif_idx};
	struct mm_add_if_req add = {.type = ap ? MM_AP : MM_STA};
	struct mm_add_if_cfm cfm = {0};
	int ret;

	if (!vif_missing && ap_vif == ap) {
		return 0;
	}
	if (!vif_missing) {
		ret = bflb_wifi_ipc_send_cmd(d, MM_REMOVE_IF_REQ, MM_REMOVE_IF_CFM,
					    &remove, sizeof(remove), NULL, 0);
		if (ret) {
			return ret;
		}
		vif_missing = true;
	}
	memcpy(add.addr.array, d->mac_addr, sizeof(add.addr.array));
	ret = bflb_wifi_ipc_send_cmd(d, MM_ADD_IF_REQ, MM_ADD_IF_CFM,
				    &add, sizeof(add), &cfm, sizeof(cfm));
	if (ret || cfm.status) {
		return ret ? ret : -EIO;
	}

	d->vif_idx = cfm.inst_nbr;
	ap_vif = ap;
	vif_missing = false;
	return 0;
}

int coex_ap_restore_station(void)
{
	return ap_running ? -EBUSY : switch_vif(false);
}

bool coex_ap_running(void)
{
	return ap_running;
}

int coex_ap_start(const uint8_t *ssid, uint8_t len, uint8_t channel, uint8_t power,
		  uint16_t interval, uint8_t dtim)
{
	static const uint8_t rates[] = {0x82, 0x84, 0x8b, 0x96, 0x12, 0x24,
					0x48, 0x6c, 0x0c, 0x18, 0x30, 0x60};
	struct bflb_wifi_dev *d = &bflb_wifi;
	struct apm_start_cfm cfm = {0};
	uint16_t freq = 2407 + 5 * channel;
	struct apm_start_req req = {
		.chan = {.freq = freq, .tx_power = power},
		.center_freq1 = freq,
		.bcn_int = interval,
		.flags = AP_OPEN_FLAGS,
		.ctrl_port_ethertype = sys_cpu_to_be16(NET_ETH_PTYPE_EAPOL),
		.tim_len = 6,
		.apm_emb_enabled = true,
		.beacon_period = dtim,
		.qos_supported = 1,
	};
	int ret;

	if (ap_running || d->connected) {
		return -EBUSY;
	}
	if (!len || len > sizeof(req.ssid.array) || !channel || channel > 13 ||
	    power > 20 || interval < 15 || !dtim) {
		return -EINVAL;
	}
	if (!d->fw_ready) {
		return -EAGAIN;
	}
	ret = bflb_wifi_mac_init(d);
	if (ret) {
		return ret;
	}
	ret = switch_vif(true);
	if (ret) {
		(void)switch_vif(false);
		return ret;
	}

	req.vif_idx = d->vif_idx;
	req.ssid.length = len;
	memcpy(req.ssid.array, ssid, len);
	req.rate_set.length = sizeof(rates);
	memcpy(req.rate_set.array, rates, sizeof(rates));

	set_station_tracking(true);
	ret = bflb_wifi_ipc_send_cmd(d, APM_START_REQ, APM_START_CFM, &req,
				    sizeof(req), &cfm, sizeof(cfm));
	if (ret || cfm.status) {
		set_station_tracking(false);
		(void)switch_vif(false);
		return ret ? ret : -EIO;
	}

	bcmc_idx = cfm.bcmc_idx;
	ap_running = true;
	net_if_carrier_on(d->iface);
	return 0;
}

int coex_ap_stop(void)
{
	struct bflb_wifi_dev *d = &bflb_wifi;
	struct apm_stop_req req = {.vif_idx = d->vif_idx};
	int ret;

	if (ap_running) {
		ret = bflb_wifi_ipc_send_cmd(d, APM_STOP_REQ, APM_STOP_CFM, &req,
					    sizeof(req), NULL, 0);
		if (ret) {
			return ret;
		}
		ap_running = false;
		set_station_tracking(false);
		net_if_carrier_off(d->iface);
	}
	return switch_vif(false);
}

static int find_station(const uint8_t *mac)
{
	k_spinlock_key_t key = k_spin_lock(&station_lock);
	int idx = -ENOENT;

	for (size_t i = 0; i < AP_STA_COUNT; i++) {
		if (stations[i][AP_STA_VALID] && !memcmp(stations[i], mac, 6)) {
			idx = i;
			break;
		}
	}
	k_spin_unlock(&station_lock, key);
	return idx;
}

int coex_ap_delete_station(const uint8_t *mac)
{
	struct bflb_wifi_dev *d = &bflb_wifi;
	struct apm_sta_del_cfm cfm = {0};
	int ret;

	if (!ap_running) {
		return 0;
	}
	for (size_t i = 0; i < AP_STA_COUNT; i++) {
		struct apm_sta_del_req req = {.vif_idx = d->vif_idx, .sta_idx = i};
		k_spinlock_key_t key = k_spin_lock(&station_lock);
		bool match = stations[i][AP_STA_VALID] &&
			     ((mac[0] & 1) || !memcmp(stations[i], mac, 6));

		k_spin_unlock(&station_lock, key);
		if (!match) {
			continue;
		}
		ret = bflb_wifi_ipc_send_cmd(d, APM_STA_DEL_REQ, APM_STA_DEL_CFM, &req,
					    sizeof(req), &cfm, sizeof(cfm));
		if (ret || cfm.status) {
			return ret ? ret : -EIO;
		}
	}
	return 0;
}

void coex_ap_tx(const uint8_t *frame, uint16_t len)
{
	int idx = (frame[0] & 1) ? bcmc_idx : find_station(frame);

	if (idx >= 0) {
		bflb_wifi_tx_eth(frame, len, bflb_wifi.vif_idx, idx);
	}
}
