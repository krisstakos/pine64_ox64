/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BFLB_COEX_AP_H
#define BFLB_COEX_AP_H

#include <stdbool.h>
#include <stdint.h>

int coex_ap_start(const uint8_t *ssid, uint8_t len, uint8_t channel, uint8_t power,
		  uint16_t interval, uint8_t dtim);
int coex_ap_stop(void);
int coex_ap_restore_station(void);
bool coex_ap_running(void);
int coex_ap_delete_station(const uint8_t *mac);
void coex_ap_tx(const uint8_t *frame, uint16_t len);

#endif
