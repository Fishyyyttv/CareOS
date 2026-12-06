/* =============================================================================
 * CareOS - drivers/net/virtio_net.c
 * VirtIO network device (legacy or modern PCI), polled RX/TX, no offloads.
 * Used as a fallback NIC by the e1000 front-end (drivers/net/e1000.c) when no
 * Intel NIC exists:  qemu ... -netdev user,id=n -device virtio-net-pci,netdev=n
 * ============================================================================= */
#include "virtio.h"

#define VIRTIO_NET_F_MAC    (1u << 5)
#define VIRTIO_NET_F_STATUS (1u << 16)
#define RX_N   64
#define TX_N   16
#define BUF_SZ 2048
#define SPIN   2000000u

extern void net_handle_frame(const u8 *frame, u32 len);
extern void net_count_tx(u32 len);

static virtio_dev_t vd;
static vq_t rxq, txq;
static bool up;
static u8 mac[6];
static u32 hdr_len;
static u8 rxq_mem[VQ_BYTES] __attribute__((aligned(4096)));
static u8 txq_mem[VQ_BYTES] __attribute__((aligned(4096)));
static u8 rx_bufs[RX_N][BUF_SZ] __attribute__((aligned(16)));
static u8 tx_bufs[TX_N][BUF_SZ] __attribute__((aligned(16)));
static u16 tx_free[TX_N];
static u32 tx_nfree;

static void rx_post(u16 i) {
    rxq.desc[i].addr = (u64)(uintptr_t)rx_bufs[i];
    rxq.desc[i].len = BUF_SZ;
    rxq.desc[i].flags = VIRTQ_DESC_F_WRITE;
    rxq.desc[i].next = 0;
    virtq_submit(&rxq, i);
}

bool virtio_net_is_up(void) { return up; }
const u8 *virtio_net_get_mac(void) { return mac; }
u32 virtio_net_link_mbps(void) {
    if (!up) return 0;
    if (vd.features & VIRTIO_NET_F_STATUS) {
        u32 st = virtio_cfg_read32(&vd, 4) & 0xFFFF;     /* mac[6] lives at 0..5; status at 6 */
        (void)st;
        u8 lo = virtio_cfg_read8(&vd, 6);
        return (lo & 1) ? 1000 : 0;
    }
    return 1000;
}

void virtio_net_poll(void) {
    if (!up) return;
    u16 id; u32 len;
    for (u32 n = 0; n < RX_N && virtq_poll(&rxq, &id, &len); n++) {
        if (id < RX_N && len > hdr_len)
            net_handle_frame(rx_bufs[id] + hdr_len, len - hdr_len);
        if (id < RX_N) rx_post(id);
        virtio_notify(&vd, &rxq);
    }
}

void virtio_net_send(const u8 *frame, u32 len) {
    if (!up || !frame || len == 0 || len > BUF_SZ - hdr_len) return;
    net_count_tx(len);
    u16 id; u32 l;
    while (virtq_poll(&txq, &id, &l)) tx_free[tx_nfree++] = id;     /* reap */
    for (u32 i = 0; i < SPIN && tx_nfree == 0; i++) {
        while (virtq_poll(&txq, &id, &l)) tx_free[tx_nfree++] = id;
        __asm__ volatile("pause");
    }
    if (tx_nfree == 0) return;                                       /* drop */
    u16 b = tx_free[--tx_nfree];
    kmemset(tx_bufs[b], 0, hdr_len);
    kmemcpy(tx_bufs[b] + hdr_len, frame, len);
    txq.desc[b].addr = (u64)(uintptr_t)tx_bufs[b];
    txq.desc[b].len = hdr_len + len;
    txq.desc[b].flags = 0;
    txq.desc[b].next = 0;
    virtq_submit(&txq, b);
    virtio_notify(&vd, &txq);
}

void virtio_net_init(void) {
    pci_device_t *p = virtio_find(VIRTIO_ID_NET, 0);
    if (!p) return;
    if (virtio_dev_init(p, &vd, VIRTIO_NET_F_MAC | VIRTIO_NET_F_STATUS)) return;
    hdr_len = vd.modern ? 12 : 10;
    if (virtio_vq_setup(&vd, 0, &rxq, rxq_mem) || virtio_vq_setup(&vd, 1, &txq, txq_mem)) {
        blk_log("[vnet] queue setup failed\n");
        return;
    }
    if (vd.features & VIRTIO_NET_F_MAC) {
        for (int i = 0; i < 6; i++) mac[i] = virtio_cfg_read8(&vd, (u32)i);
    } else {
        static const u8 def[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
        kmemcpy(mac, def, 6);
    }
    for (u16 i = 0; i < RX_N && i < rxq.size; i++) rx_post(i);
    for (u16 i = 0; i < TX_N && i < txq.size; i++) tx_free[tx_nfree++] = i;
    virtio_driver_ok(&vd);
    virtio_notify(&vd, &rxq);
    up = true;
    pci_claim(p, "virtio network");
    serial_write(vd.modern ? "[vnet] virtio-net (modern) MAC=" : "[vnet] virtio-net (legacy) MAC=");
    for (int i = 0; i < 6; i++) {
        char t[4]; kutoa(mac[i], t, 16);
        if (mac[i] < 16) serial_write("0");
        serial_write(t);
        if (i < 5) serial_write(":");
    }
    serial_write("\n");
}
