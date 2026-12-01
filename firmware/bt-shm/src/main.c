/*
 * BL808 M0: Bluetooth controller with HCI over shared SRAM to Linux on D0.
 *
 * Counterpart of the Linux btbflb driver (drivers/bluetooth/btbflb.c); the
 * window layout and record format are described there and must match:
 *
 *   0x000 magic "BTX1" (written last)   0x004 version 1
 *   0x010 d2m_wr  0x014 d2m_rd  0x018 m2d_wr  0x01c m2d_rd
 *   0x080 D0->M0 ring, 0x1000 M0->D0 ring, 0xf80 bytes each
 *   record = le32 length + H4 packet (type byte first), padded to 4;
 *   length 0xffffffff = continue at offset 0; one word always kept free.
 *
 * Doorbells: IPC channel 2 (bits 6..8 = reset, write, read). Each IPC block
 * has two directions: a write to +0x00 latches in the status at +0x24
 * (ack +0x28, unmask +0x2c), a write to +0x20 latches at +0x04. D0 rings
 * us by writing IPC0 (0x2000a800) +0x00, so our side is IPC0 +0x20..+0x30
 * (CLIC IRQ 19); we ring D0 by writing IPC2 (0x30005000) +0x00, which D0
 * sees at IPC2 +0x24 (D0 IRQ 54). Board-probed, matches the Wi-Fi image.
 *
 * The window is accessed through the uncached 0x22xxxxxx alias.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/irq.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/buf.h>
#include <zephyr/bluetooth/hci_raw.h>

#define SHM_BASE	0x22039000UL

#define SHM_MAGIC	0x31585442	/* "BTX1" */
#define SHM_VERSION	1

#define OFF_MAGIC	0x000
#define OFF_VERSION	0x004
#define OFF_D2M_WR	0x010
#define OFF_D2M_RD	0x014
#define OFF_M2D_WR	0x018
#define OFF_M2D_RD	0x01c
#define OFF_D2M_BUF	0x080
#define OFF_M2D_BUF	0x1000
#define RING_SIZE	0xf80
#define REC_WRAP	0xffffffffU
#define REC_MAX		(RING_SIZE / 2)

#define IPC_M0_BASE	0x2000a820UL	/* our status/ack/unmask (IPC0 hi half) */
#define IPC_D0_BASE	0x30005000UL	/* write +0 to ring D0 (IPC2 lo half) */
#define IPC_ISWR	0x00	/* in IPC_D0_BASE */
#define IPC_IRSRR	0x04	/* this and below: in IPC_M0_BASE */
#define IPC_ICR		0x08
#define IPC_IUSR	0x0c
#define IPC_IUCR	0x10
#define IPC_M0_IRQ	19		/* IRQ_NUM_BASE 16 + IPC_M0 3 */

enum { EV_RESET, EV_WRITE, EV_READ, EV_MAX };
#define EV_SHIFT	(EV_MAX * 2)	/* IPC channel 2 */
#define EV_BIT(ev)	BIT(EV_SHIFT + (ev))
#define EV_MASK		(EV_BIT(EV_RESET) | EV_BIT(EV_WRITE) | EV_BIT(EV_READ))

static K_SEM_DEFINE(d2m_sem, 0, 1);	/* D0 produced */
static K_SEM_DEFINE(m2d_sem, 0, 1);	/* D0 consumed */
static K_FIFO_DEFINE(rx_queue);		/* controller -> host */

static K_THREAD_STACK_DEFINE(d2m_stack, 2048);
static struct k_thread d2m_thread;

static inline uint32_t shm_rd(uint32_t off)
{
	return sys_read32(SHM_BASE + off);
}

static inline void shm_wr(uint32_t off, uint32_t val)
{
	sys_write32(val, SHM_BASE + off);
}

static inline void barrier(void)
{
	__asm__ volatile("fence rw, rw" ::: "memory");
}

static void ring_d0(int ev)
{
	sys_write32(EV_BIT(ev), IPC_D0_BASE + IPC_ISWR);
}

static uint32_t used(uint32_t rd, uint32_t wr)
{
	return (wr + RING_SIZE - rd) % RING_SIZE;
}

static bool index_ok(uint32_t idx)
{
	return idx < RING_SIZE && (idx & 3) == 0;
}

static void ipc_isr(const void *arg)
{
	uint32_t st = sys_read32(IPC_M0_BASE + IPC_IRSRR) & EV_MASK;

	ARG_UNUSED(arg);
	sys_write32(st, IPC_M0_BASE + IPC_ICR);
	if (st & EV_BIT(EV_WRITE)) {
		k_sem_give(&d2m_sem);
	}
	if (st & EV_BIT(EV_READ)) {
		k_sem_give(&m2d_sem);
	}
}

/* Copy to the uncached window with word stores only */
static void shm_copy_to(uint32_t off, const uint8_t *src, uint32_t len)
{
	uint32_t w;

	for (uint32_t i = 0; i < len; i += 4) {
		w = 0;
		memcpy(&w, src + i, MIN(4U, len - i));
		shm_wr(off + i, w);
	}
}

static void shm_copy_from(uint8_t *dst, uint32_t off, uint32_t len)
{
	uint32_t w;

	for (uint32_t i = 0; i < len; i += 4) {
		w = shm_rd(off + i);
		memcpy(dst + i, &w, MIN(4U, len - i));
	}
}

/* M0 -> D0: one H4 packet (type byte first). Blocks while the ring is full. */
static void m2d_put(const uint8_t *pkt, uint32_t len)
{
	uint32_t need = 4 + ROUND_UP(len, 4);

	if (len > REC_MAX) {
		return;
	}

	for (;;) {
		uint32_t rd = shm_rd(OFF_M2D_RD), wr = shm_rd(OFF_M2D_WR);
		uint32_t space, tail;

		if (!index_ok(rd) || !index_ok(wr)) {
			/*
			 * D0 not attached, or the window was overwritten:
			 * drop, and never write outside the ring. D0 sees the
			 * bad index and restarts us.
			 */
			return;
		}
		space = RING_SIZE - 4 - used(rd, wr);
		tail = RING_SIZE - wr;
		if (tail < need) {
			if (space >= tail + need) {
				shm_wr(OFF_M2D_BUF + wr, REC_WRAP);
				wr = 0;
			} else {
				goto wait;
			}
		} else if (space < need) {
			goto wait;
		}

		shm_wr(OFF_M2D_BUF + wr, len);
		shm_copy_to(OFF_M2D_BUF + wr + 4, pkt, len);
		barrier();
		shm_wr(OFF_M2D_WR, (wr + need) % RING_SIZE);
		ring_d0(EV_WRITE);
		return;
wait:
		/* the poll timeout covers a missed doorbell */
		k_sem_take(&m2d_sem, K_MSEC(20));
	}
}

/* D0 -> M0: drain records into the controller */
static void d2m_entry(void *p1, void *p2, void *p3)
{
	static uint8_t pkt[REC_MAX];

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		bool consumed = false;

		for (;;) {
			uint32_t rd = shm_rd(OFF_D2M_RD), wr = shm_rd(OFF_D2M_WR);
			uint32_t len;
			struct net_buf *buf;

			if (!index_ok(wr) || rd == wr) {
				break;
			}
			len = shm_rd(OFF_D2M_BUF + rd);
			if (len == REC_WRAP) {
				shm_wr(OFF_D2M_RD, 0);
				consumed = true;
				continue;
			}
			if (len < 2 || len > REC_MAX || 4 + ROUND_UP(len, 4) > used(rd, wr) ||
			    rd + 4 + ROUND_UP(len, 4) > RING_SIZE) {
				/* corrupt: drop everything queued */
				shm_wr(OFF_D2M_RD, wr);
				consumed = true;
				break;
			}
			shm_copy_from(pkt, OFF_D2M_BUF + rd + 4, len);
			shm_wr(OFF_D2M_RD, (rd + 4 + ROUND_UP(len, 4)) % RING_SIZE);
			consumed = true;

			buf = bt_buf_get_tx(bt_buf_type_from_h4(pkt[0], BT_BUF_OUT),
					    K_FOREVER, pkt + 1, len - 1);
			if (buf && bt_send(buf)) {
				net_buf_unref(buf);
			}
		}
		if (consumed) {
			ring_d0(EV_READ);
		}
		k_sem_take(&d2m_sem, K_MSEC(50));
	}
}

int main(void)
{
	/* rings empty, not ready until the magic is in place */
	shm_wr(OFF_MAGIC, 0);
	shm_wr(OFF_VERSION, SHM_VERSION);
	shm_wr(OFF_D2M_WR, 0);
	shm_wr(OFF_D2M_RD, 0);
	shm_wr(OFF_M2D_WR, 0);
	shm_wr(OFF_M2D_RD, 0);

	sys_write32(EV_MASK, IPC_M0_BASE + IPC_ICR);
	IRQ_CONNECT(IPC_M0_IRQ, 1, ipc_isr, NULL, 0);
	irq_enable(IPC_M0_IRQ);
	sys_write32(EV_MASK, IPC_M0_BASE + IPC_IUSR);

	bt_enable_raw(&rx_queue);

	k_thread_create(&d2m_thread, d2m_stack, K_THREAD_STACK_SIZEOF(d2m_stack),
			d2m_entry, NULL, NULL, NULL, K_PRIO_COOP(7), 0, K_NO_WAIT);

	barrier();
	shm_wr(OFF_MAGIC, SHM_MAGIC);
	ring_d0(EV_RESET);

	for (;;) {
		struct net_buf *buf = k_fifo_get(&rx_queue, K_FOREVER);

		m2d_put(buf->data, buf->len);
		net_buf_unref(buf);
	}
	return 0;
}
