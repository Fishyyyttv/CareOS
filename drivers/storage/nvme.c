/* =============================================================================
 * CareOS - drivers/storage/nvme.c
 * NVMe 1.x driver: one admin queue pair + one I/O queue pair, polled
 * completions, namespace 1 with 512-byte LBAs, PRP-list transfers through a
 * 64 KiB bounce buffer. QEMU: -drive if=none,id=n,file=X -device nvme,drive=n,serial=x
 * ============================================================================= */
#include "blk.h"

#define NVME_CAP    0x00
#define NVME_CC     0x14
#define NVME_CSTS   0x1C
#define NVME_AQA    0x24
#define NVME_ASQ    0x28
#define NVME_ACQ    0x30
#define QD          16
#define SPIN        60000000u

typedef struct { u32 d[16]; } nvme_sqe_t;
typedef struct { u32 d[4]; }  nvme_cqe_t;

typedef struct {
    nvme_sqe_t *sq; nvme_cqe_t *cq;
    u32 sq_tail, cq_head, phase;
    volatile u32 *sq_db, *cq_db;
    u16 cid;
} nvme_q_t;

static volatile u8 *regs;
static nvme_q_t adminq, ioq;
static u32 nsid = 1;

static nvme_sqe_t asq_mem[QD] __attribute__((aligned(4096)));
static nvme_cqe_t acq_mem[QD] __attribute__((aligned(4096)));
static nvme_sqe_t isq_mem[QD] __attribute__((aligned(4096)));
static nvme_cqe_t icq_mem[QD] __attribute__((aligned(4096)));
static u8  ident[4096]               __attribute__((aligned(4096)));
#define NVME_XFER 128u                  /* sectors per command: every controller takes 64 KiB, not every one more */
static u8  bounce[NVME_XFER * 512] __attribute__((aligned(4096)));
static u64 prp_list[512]             __attribute__((aligned(4096)));

static inline u32 rd32(u32 off) { return *(volatile u32 *)(regs + off); }
static inline void wr32(u32 off, u32 v) { *(volatile u32 *)(regs + off) = v; }
static inline u64 rd64(u32 off) { return (u64)rd32(off) | ((u64)rd32(off + 4) << 32); }
static inline void wr64(u32 off, u64 v) { wr32(off, (u32)v); wr32(off + 4, (u32)(v >> 32)); }

/* returns status field (0 = success) or negative on timeout */
static int nvme_submit(nvme_q_t *q, const nvme_sqe_t *cmd) {
    nvme_sqe_t *e = &q->sq[q->sq_tail];
    *e = *cmd;
    u16 cid = ++q->cid;
    e->d[0] = (e->d[0] & 0xFFFFu) | ((u32)cid << 16);
    __asm__ volatile("mfence" ::: "memory");
    q->sq_tail = (q->sq_tail + 1) % QD;
    *q->sq_db = q->sq_tail;

    for (u32 i = 0; i < SPIN; i++) {
        volatile nvme_cqe_t *c = &q->cq[q->cq_head];
        u32 dw3 = c->d[3];
        if (((dw3 >> 16) & 1u) == q->phase) {
            u32 status = (dw3 >> 17) & 0x7FFF;
            q->cq_head++;
            if (q->cq_head == QD) { q->cq_head = 0; q->phase ^= 1u; }
            *q->cq_db = q->cq_head;
            return (int)status;
        }
        __asm__ volatile("pause");
    }
    return -1000;
}

static int nvme_rw(void *ctx, u32 opc, u64 lba, u32 n, int has_data) {
    (void)ctx;
    nvme_sqe_t c; kmemset(&c, 0, sizeof c);
    c.d[0] = opc;
    c.d[1] = nsid;
    if (has_data) {
        u32 bytes = n * 512;
        u64 p1 = (u64)(uintptr_t)bounce;
        c.d[6] = (u32)p1; c.d[7] = (u32)(p1 >> 32);
        if (bytes > 4096) {
            if (bytes <= 8192) {
                u64 p2 = p1 + 4096;
                c.d[8] = (u32)p2; c.d[9] = (u32)(p2 >> 32);
            } else {
                u32 pages = (bytes + 4095) / 4096;
                for (u32 i = 1; i < pages; i++) prp_list[i - 1] = p1 + 4096ull * i;
                u64 p2 = (u64)(uintptr_t)prp_list;
                c.d[8] = (u32)p2; c.d[9] = (u32)(p2 >> 32);
            }
        }
        c.d[10] = (u32)lba; c.d[11] = (u32)(lba >> 32);
        c.d[12] = n - 1;
    }
    return nvme_submit(&ioq, &c);
}

static int nvme_read(void *ctx, u64 lba, u32 n, void *buf) {
    for (u8 *to = buf; n; ) {
        u32 k = n < NVME_XFER ? n : NVME_XFER;
        int r = nvme_rw(ctx, 0x02, lba, k, 1);
        if (r) return r;
        kmemcpy(to, bounce, (size_t)k * 512);
        to += k * 512; lba += k; n -= k;
    }
    return 0;
}
static int nvme_write(void *ctx, u64 lba, u32 n, const void *buf) {
    for (const u8 *from = buf; n; ) {
        u32 k = n < NVME_XFER ? n : NVME_XFER;
        kmemcpy(bounce, from, (size_t)k * 512);
        int r = nvme_rw(ctx, 0x01, lba, k, 1);
        if (r) return r;
        from += k * 512; lba += k; n -= k;
    }
    return 0;
}
static int nvme_flush(void *ctx) { return nvme_rw(ctx, 0x00, 0, 0, 0); }

static int wait_rdy(u32 want) {
    for (u32 i = 0; i < SPIN; i++) {
        if ((rd32(NVME_CSTS) & 1u) == want) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

static void nvme_probe(pci_device_t *d) {
    u32 sz = 0;
    u64 bar = pci_bar_mmio(d, 0, &sz);
    if (!bar) { blk_log("[nvme] no BAR0\n"); return; }
    regs = (volatile u8 *)(uintptr_t)bar;
    u64 cap = rd64(NVME_CAP);
    u32 dstrd = (u32)((cap >> 32) & 0xF);
    u32 stride = 4u << dstrd;

    wr32(NVME_CC, 0);                                   /* disable */
    if (wait_rdy(0)) { blk_log("[nvme] reset timeout\n"); return; }

    kmemset(asq_mem, 0, sizeof asq_mem); kmemset(acq_mem, 0, sizeof acq_mem);
    kmemset(isq_mem, 0, sizeof isq_mem); kmemset(icq_mem, 0, sizeof icq_mem);
    adminq.sq = asq_mem; adminq.cq = acq_mem; adminq.phase = 1;
    adminq.sq_db = (volatile u32 *)(regs + 0x1000);
    adminq.cq_db = (volatile u32 *)(regs + 0x1000 + stride);
    ioq.sq = isq_mem; ioq.cq = icq_mem; ioq.phase = 1;
    ioq.sq_db = (volatile u32 *)(regs + 0x1000 + 2 * stride);
    ioq.cq_db = (volatile u32 *)(regs + 0x1000 + 3 * stride);

    wr32(NVME_AQA, ((QD - 1) << 16) | (QD - 1));
    wr64(NVME_ASQ, (u64)(uintptr_t)asq_mem);
    wr64(NVME_ACQ, (u64)(uintptr_t)acq_mem);
    /* IOCQES=4 (16B), IOSQES=6 (64B), MPS=0 (4 KiB), CSS=0 (NVM), EN */
    wr32(NVME_CC, (4u << 20) | (6u << 16) | 1u);
    if (wait_rdy(1)) { blk_log("[nvme] enable timeout\n"); return; }

    nvme_sqe_t c;
    /* Identify controller */
    kmemset(&c, 0, sizeof c); kmemset(ident, 0, sizeof ident);
    c.d[0] = 0x06; c.d[6] = (u32)(uintptr_t)ident; c.d[10] = 1;
    if (nvme_submit(&adminq, &c)) { blk_log("[nvme] identify ctrl failed\n"); return; }
    char model[41];
    for (int i = 0; i < 40; i++) model[i] = (char)ident[24 + i];
    model[40] = 0;
    for (int i = 39; i >= 0 && model[i] == ' '; i--) model[i] = 0;

    /* Create I/O completion queue 1, then submission queue 1 */
    kmemset(&c, 0, sizeof c);
    c.d[0] = 0x05; c.d[6] = (u32)(uintptr_t)icq_mem;
    c.d[10] = ((QD - 1) << 16) | 1; c.d[11] = 1;        /* PC, interrupts disabled */
    if (nvme_submit(&adminq, &c)) { blk_log("[nvme] create CQ failed\n"); return; }
    kmemset(&c, 0, sizeof c);
    c.d[0] = 0x01; c.d[6] = (u32)(uintptr_t)isq_mem;
    c.d[10] = ((QD - 1) << 16) | 1; c.d[11] = (1u << 16) | 1;
    if (nvme_submit(&adminq, &c)) { blk_log("[nvme] create SQ failed\n"); return; }

    /* Identify namespace 1 */
    kmemset(&c, 0, sizeof c); kmemset(ident, 0, sizeof ident);
    c.d[0] = 0x06; c.d[1] = nsid; c.d[6] = (u32)(uintptr_t)ident; c.d[10] = 0;
    if (nvme_submit(&adminq, &c)) { blk_log("[nvme] identify ns failed\n"); return; }
    u64 nsze = *(u64 *)ident;
    u8 flbas = ident[26] & 0xF;
    u32 lbaf = *(u32 *)(ident + 128 + 4 * flbas);
    u32 lbads = (lbaf >> 16) & 0xFF;
    if (lbads != 9) { blk_log_u64("[nvme] unsupported LBA size shift ", lbads); return; }

    blk_dev_t dev; kmemset(&dev, 0, sizeof dev);
    kstrcpy(dev.name, "nvme0");
    kstrcpy(dev.model, model);
    dev.sectors = nsze; dev.ctx = NULL;
    dev.read = nvme_read; dev.write = nvme_write; dev.flush = nvme_flush;
    blk_register(&dev);
    serial_write("[nvme] "); serial_write(model);
    blk_log_u64(" sectors=", nsze);
}

void nvme_init(void) {
    for (u32 i = 0; i < pci_device_count(); i++) {
        pci_device_t *d = pci_device_get(i);
        if (d->class_code == 0x01 && d->subclass == 0x08) {
            blk_log("[nvme] controller found\n");
            nvme_probe(d);
            pci_claim(d, "NVMe storage");
            break;
        }
    }
}
