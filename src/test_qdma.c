// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the patched polling path up to RX metadata, with coherent mock RAM.
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define BIT(n) (1u << (n))
#define GENMASK(h,l) (UINT32_MAX >> (31-(h)) & (UINT32_MAX << (l)))
#define FIELD_GET(mask,val) ((val) & (mask))
#define le32_to_cpu(x) (x)
#define dma_unmap_unaligned(...) ((void)0)
#define dma_unmap_single(...) ((void)0)
#define AIROHA_RX_BUF_SIZE 2048
struct airoha_qdma_desc { unsigned ctrl, addr; };
struct mock_ring {
	struct airoha_qdma_desc desc[8];
	int head, ndesc, seen, overflow, rejected;
	bool rx_head_aligned, rx_drop_chain;
};
static void recycle(struct mock_ring *q)
{
	if (q->head & 1)
		q->desc[q->head-1].ctrl = q->desc[q->head].ctrl = 0;
	q->head = (q->head + 1) % q->ndesc;
}
#define airoha_qdma_recycle_rx_desc(d,q,i) recycle(q)
static int poll_rx(struct mock_ring *q)
{
	struct airoha_qdma_desc *desc;
	unsigned desc_ctrl, dma_addr, length;
	int n;
	bool more;
#include "rx_path.h"
	return length;
}
int main(void)
{
	struct mock_ring q = {.ndesc=8};
	assert(poll_rx(&q) == -EAGAIN);
	q.desc[2].ctrl = BIT(31) | 60;
	assert(poll_rx(&q) == 60 && q.head == 2);
	recycle(&q);
	q.desc[4].ctrl = BIT(31) | BIT(29) | 100;
	assert(poll_rx(&q) == -EAGAIN && q.head == 3 && q.seen == 1);
	q.desc[3].ctrl = BIT(31) | 78;
	assert(poll_rx(&q) == 78);
	recycle(&q);
	q.desc[5].ctrl = BIT(31) | 60;
	assert(poll_rx(&q) == -EAGAIN && q.rx_drop_chain);
	assert(poll_rx(&q) == -EAGAIN && !q.rx_drop_chain);
	q.desc[6].ctrl = BIT(31) | 2049;
	q.desc[7].ctrl = BIT(31);
	assert(poll_rx(&q) == -EAGAIN);
	assert(poll_rx(&q) == -EAGAIN && q.head == 0);
	q.desc[0].ctrl = 0xc0000800;
	assert(poll_rx(&q) == 2048 && q.overflow == 1 && q.rejected == 4);
	puts("QDMA order, pair reuse, scatter, invalid lengths, wrap and overflow OK");
}
