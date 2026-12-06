/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BFLB_COEX_SHM_H
#define BFLB_COEX_SHM_H

/* Keep in sync with the Ox64 coex-net firmware. All words are little endian. */
#define SHM_BASE	0x22037000
#define SHM_SIZE	0x2000
#define SHM_MAGIC	0x31584657 /* "WFX1" */
#define SHM_VERSION	5
#define MAGIC		0x00
#define VERSION		0x04
#define GENERATION	0x08
#define HOST_UP		0x0c
#define LINK_UP		0x10
#define MAC		0x14
#define D2M_HEAD	0x20
#define D2M_TAIL	0x24
#define M2D_HEAD	0x28
#define M2D_TAIL	0x2c
#define CMD_SEQ		0x30
#define CMD_ACK		0x34
#define DONE_SEQ	0x38
#define DONE_STATUS	0x3c
#define SCAN_HEAD	0x40
#define LINK_BSSID	0x44
#define LINK_CHANNEL	0x4c
#define LINK_RSSI	0x50
#define SCAN_TAIL	0x54

/* Available before the firmware publishes MAGIC. D0 supplies CSPRNG data. */
#define ENTROPY_SEQ	0x58
#define ENTROPY_ACK	0x5c
#define ENTROPY_DATA	0x60
#define ENTROPY_LEN	64

/* The station table is stable when the sequence is even and unchanged. */
#define AP_STA_SEQ	0xa0
#define AP_STA_TABLE	0xa4
#define AP_STA_COUNT	6
#define AP_STA_SIZE	8
#define AP_STA_RSSI	6
#define AP_STA_VALID	7

#define D2M_SLOTS	0x100
#define M2D_SLOTS	0x1000
#define SLOT_COUNT	2
#define SLOT_SIZE	0x600
#define FRAME_MAX	1518

/* D0 writes the mailbox before CMD_SEQ; M0 clears the credential before CMD_ACK. */
#define CMD_OP		0xd00
#define CMD_SECURITY	0xd04
#define CMD_CHANNEL	0xd08
#define CMD_SSID_LEN	0xd0c
#define CMD_BSSID	0xd10
#define CMD_SSID	0xd18
#define CMD_CRED_LEN	0xd38
#define CMD_CRED	0xd3c
#define LINK_BSS	0xd80
#define CMD_AP_TIMING	0xe20 /* beacon interval in bits 0-15, DTIM in 16-23 */
#define CMD_AP_POWER	0xe24 /* dBm */
#define COEX_SSID_MAX	32
#define COEX_PMK_LEN	32
#define COEX_SAE_MIN	8
#define COEX_CRED_MAX	64

#define COEX_OP_SCAN		1
#define COEX_OP_CONNECT		2
#define COEX_OP_DISCONNECT	3

#define COEX_OP_START_AP	4
#define COEX_OP_STOP_AP		5
#define COEX_OP_DEL_AP_STA	6

#define COEX_OPEN	0
#define COEX_WPA2_PSK	1
#define COEX_WPA3_SAE	2

/* The scan ring contains the cached SSID and unmodified security IEs.
 * Entry sequence tags let a newly attached Linux driver discard old results.
 */
#define SCAN_RESULTS	0x1c00
#define SCAN_ENTRY_SIZE	160
#define SCAN_SLOTS	6
#define SCAN_SEQ	0
#define SCAN_SSID_LEN	4
#define SCAN_CHANNEL	5
#define SCAN_RSSI	6
#define SCAN_IE_LEN	7
#define SCAN_BSSID	8
#define SCAN_CAPS	14
#define SCAN_BEACON	16
#define SCAN_SSID	20
#define SCAN_IES	52
#define SCAN_IES_MAX	108

#endif
