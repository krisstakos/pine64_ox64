/* SPDX-License-Identifier: Apache-2.0 */
/* Diagnostic event ring, read by Linux through /dev/mem (OX64_TRACE builds only). */
#ifndef OX64_TRACE_H
#define OX64_TRACE_H

#include <stdint.h>

enum {
	TR_E2A = 1,		/* a = msg id, b = first payload word */
	TR_POST_EVENT,		/* a = code, b = value */
	TR_CONNECT_REQ,		/* a = 0 enter / 1 return, b = ret */
	TR_DISCONNECT_REQ,	/* a = 0 enter / 1 return, b = ret */
	TR_IPC_CMD,		/* a = msg id, b = ret */
	TR_SET_KEY,		/* a = vif | sta << 8, b = pairwise | key_idx << 8 | ret << 16 */
	TR_EAPOL_TX_WAIT,	/* b = ret */
	TR_EAPOL_RX,		/* a = len, b = key info */
	TR_SUPP_STATE,		/* a = new wpa_state */
	TR_BRIDGE_CMD,		/* a = op, b = seq */
	TR_BRIDGE_DONE,		/* a = op, b = status */
	TR_NET_EVENT,		/* a = 1 connect / 2 disconnect, b = status */
	TR_FINISH_CONNECT,	/* a = iface state, b = ret */
	TR_EAPOL_TX,		/* a = key info, b = vif | sta << 8 | ret << 16 */
	TR_TX_STATUS,		/* a = descriptor, b = status word (bit 23: acked) */
};

#ifdef OX64_TRACE
void ox64_trace(uint16_t event, uint16_t a, uint32_t b);
#else
static inline void ox64_trace(uint16_t event, uint16_t a, uint32_t b)
{
	(void)event; (void)a; (void)b;
}
#endif

#endif
