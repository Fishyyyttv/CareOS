/* =============================================================================
 * CareOS - drivers/storage/ahci.c
 * AHCI 1.x SATA driver (polled, one command slot, DMA via a 64 KiB bounce
 * buffer). Registers one blk_dev_t per attached SATA disk. Tested with
 * QEMU "-device ahci" + "-device ide-hd,bus=ahci.0".
 * ============================================================================= */
#include "blk.h"

#define HBA_GHC   0x04
#define HBA_PI    0x0C
#define GHC_HR    (1u << 0)
#define GHC_AE    (1u << 31)

#define P_CLB     0x00
#define P_CLBU    0x04
#define P_FB      0x08
#define P_FBU     0x0C
#define P_IS      0x10
#define P_IE      0x14
#define P_CMD     0x18
#define P_TFD     0x20
#define P_SIG     0x24
#define P_SSTS    0x28
#define P_SERR    0x30
#define P_CI      0x38
#define CMD_ST    (1u << 0)
#define CMD_FRE   (1u << 4)
#define CMD_FR    (1u << 14)
#define CMD_CR    (1u << 15)
#define TFD_ERR   (1u << 0)
#define TFD_DRQ   (1u << 3)
#define TFD_BSY   (1u << 7)

#define ATA_READ_DMA_EXT   0x25
#define ATA_WRITE_DMA_EXT  0x35
#define ATA_FLUSH_EXT      0xEA
#define ATA_IDENTIFY       0xEC

#define AHCI_MAX_PORTS 4
#define SPIN 30000000u

typedef struct {
    volatile u8 *hba;
    u32  port;
} ahci_port_t;

static u8 cl_mem[AHCI_MAX_PORTS][1024]  __attribute__((aligned(1024)));
static u8 fis_mem[AHCI_MAX_PORTS][256]  __attribute__((aligned(256)));
static u8 ct_mem[AHCI_MAX_PORTS][256]   __attribute__((aligned(128)));
static u8 bounce[BLK_MAX_XFER * 512]    __attribute__((aligned(4096)));
static ahci_port_t ports[AHCI_MAX_PORTS];
static u32 nports;

static inline u32 rd(volatile u8 *b, u32 off) { return *(volatile u32 *)(b + off); }
static inline void wr(volatile u8 *b, u32 off, u32 v) { *(volatile u32 *)(b + off) = v; }
static inline volatile u8 *preg(ahci_port_t *p) { return p->hba + 0x100 + 0x80 * p->port; }

static int port_stop(volatile u8 *pr) {
    wr(pr, P_CMD, rd(pr, P_CMD) & ~(CMD_ST | CMD_FRE));
    for (u32 i = 0; i < SPIN; i++)
        if (!(rd(pr, P_CMD) & (CMD_CR | CMD_FR))) return 0;
    return -1;
}

static void port_start(volatile u8 *pr) {
    for (u32 i = 0; i < SPIN && (rd(pr, P_CMD) & CMD_CR); i++) __asm__ volatile("pause");
    wr(pr, P_CMD, rd(pr, P_CMD) | CMD_FRE);
    wr(pr, P_CMD, rd(pr, P_CMD) | CMD_ST);
}

/* Issue one command in slot 0. dir_write: 1 = host->device. */
static int port_cmd(u32 idx, u8 cmd, u64 lba, u32 count, int has_data, int dir_write, u32 bytes) {
    ahci_port_t *p = &ports[idx];
    volatile u8 *pr = preg(p);

    for (u32 i = 0; i < SPIN && (rd(pr, P_TFD) & (TFD_BSY | TFD_DRQ)); i++) __asm__ volatile("pause");
    if (rd(pr, P_TFD) & (TFD_BSY | TFD_DRQ)) return -10;

    u32 *hdr = (u32 *)cl_mem[idx];
    hdr[0] = 5u | (dir_write ? (1u << 6) : 0) | ((has_data ? 1u : 0) << 16);
    hdr[1] = 0;
    hdr[2] = (u32)(uintptr_t)ct_mem[idx];
    hdr[3] = 0;

    u8 *ct = ct_mem[idx];
    kmemset(ct, 0, 256);
    ct[0] = 0x27; ct[1] = 0x80; ct[2] = cmd; ct[3] = 0;
    ct[4] = (u8)lba; ct[5] = (u8)(lba >> 8); ct[6] = (u8)(lba >> 16);
    ct[7] = 0x40;
    ct[8] = (u8)(lba >> 24); ct[9] = (u8)(lba >> 32); ct[10] = (u8)(lba >> 40);
    ct[12] = (u8)count; ct[13] = (u8)(count >> 8);
    if (has_data) {
        u32 *prd = (u32 *)(ct + 0x80);
        prd[0] = (u32)(uintptr_t)bounce; prd[1] = 0; prd[2] = 0;
        prd[3] = (bytes - 1) | (1u << 31);
    }

    wr(pr, P_IS, 0xFFFFFFFFu);
    wr(pr, P_SERR, 0xFFFFFFFFu);
    __asm__ volatile("" ::: "memory");
    wr(pr, P_CI, 1);
    for (u32 i = 0; i < SPIN; i++) {
        if (!(rd(pr, P_CI) & 1)) break;
        if (rd(pr, P_IS) & (1u << 30)) return -11;           /* task file error */
        __asm__ volatile("pause");
    }
    if (rd(pr, P_CI) & 1) return -12;                        /* timeout */
    if (rd(pr, P_TFD) & TFD_ERR) return -13;
    return 0;
}

static int ahci_read(void *ctx, u64 lba, u32 n, void *buf) {
    u32 idx = (u32)(uintptr_t)ctx;
    int r = port_cmd(idx, ATA_READ_DMA_EXT, lba, n, 1, 0, n * 512);
    if (r) return r;
    kmemcpy(buf, bounce, (size_t)n * 512);
    return 0;
}
static int ahci_write(void *ctx, u64 lba, u32 n, const void *buf) {
    u32 idx = (u32)(uintptr_t)ctx;
    kmemcpy(bounce, buf, (size_t)n * 512);
    return port_cmd(idx, ATA_WRITE_DMA_EXT, lba, n, 1, 1, n * 512);
}
static int ahci_flush(void *ctx) {
    return port_cmd((u32)(uintptr_t)ctx, ATA_FLUSH_EXT, 0, 0, 0, 0, 0);
}

static void fix_str(const u16 *w, int off, int words, char *out) {
    for (int i = 0; i < words; i++) { out[i*2] = (char)(w[off+i] >> 8); out[i*2+1] = (char)(w[off+i] & 0xFF); }
    out[words*2] = 0;
    for (int i = words*2 - 1; i >= 0 && out[i] == ' '; i--) out[i] = 0;
}

static void ahci_probe_hba(pci_device_t *d) {
    u32 sz = 0;
    u64 bar = pci_bar_mmio(d, 5, &sz);
    if (!bar) { blk_log("[ahci] no ABAR\n"); return; }
    volatile u8 *hba = (volatile u8 *)(uintptr_t)bar;

    wr(hba, HBA_GHC, rd(hba, HBA_GHC) | GHC_AE);
    wr(hba, HBA_GHC, rd(hba, HBA_GHC) | GHC_HR);                 /* HBA reset */
    for (u32 i = 0; i < SPIN && (rd(hba, HBA_GHC) & GHC_HR); i++) __asm__ volatile("pause");
    wr(hba, HBA_GHC, GHC_AE);                                    /* IRQs stay off: polled */
    u32 pi = rd(hba, HBA_PI);
    blk_log_u64("[ahci] ports implemented mask=", pi);
    timer_wait(120);                                             /* let PHYs come up after reset */

    for (u32 n = 0; n < 32 && nports < AHCI_MAX_PORTS; n++) {
        if (!(pi & (1u << n))) continue;
        volatile u8 *pr = hba + 0x100 + 0x80 * n;
        u32 ssts = rd(pr, P_SSTS);
        if ((ssts & 0xF) != 3 || ((ssts >> 8) & 0xF) != 1) continue;   /* no device / not active */
        { u32 sg = rd(pr, P_SIG); if (sg == 0xEB140101u || sg == 0xC33C0101u || sg == 0x96690101u) continue; }  /* ATAPI/SEMB/PM: not a disk; 0xFFFFFFFF = FIS not yet received, check after start */

        u32 idx = nports;
        ports[idx].hba = hba; ports[idx].port = n;
        if (port_stop(pr)) { blk_log("[ahci] port stop timeout\n"); continue; }
        kmemset(cl_mem[idx], 0, 1024); kmemset(fis_mem[idx], 0, 256);
        wr(pr, P_CLB, (u32)(uintptr_t)cl_mem[idx]);  wr(pr, P_CLBU, 0);
        wr(pr, P_FB,  (u32)(uintptr_t)fis_mem[idx]); wr(pr, P_FBU, 0);
        wr(pr, P_SERR, 0xFFFFFFFFu); wr(pr, P_IS, 0xFFFFFFFFu); wr(pr, P_IE, 0);
        port_start(pr);
        for (u32 i = 0; i < SPIN && (rd(pr, P_TFD) & (TFD_BSY | TFD_DRQ)); i++) __asm__ volatile("pause");
        for (u32 i = 0; i < 2000000u && rd(pr, P_SIG) == 0xFFFFFFFFu; i++) __asm__ volatile("pause");
        if (rd(pr, P_SIG) != 0x00000101u) { blk_log("[ahci] port not a SATA disk\n"); continue; }

        nports++;                                  /* so port_cmd can address ports[idx] */
        int r = port_cmd(idx, ATA_IDENTIFY, 0, 0, 1, 0, 512);
        if (r) { blk_log_u64("[ahci] IDENTIFY failed rc+100=", (u64)(r + 100)); nports--; continue; }
        const u16 *id = (const u16 *)bounce;
        blk_dev_t dev; kmemset(&dev, 0, sizeof dev);
        fix_str(id, 27, 20, dev.model);
        if (id[83] & (1u << 10))
            dev.sectors = (u64)id[100] | ((u64)id[101] << 16) | ((u64)id[102] << 32) | ((u64)id[103] << 48);
        else
            dev.sectors = (u64)id[60] | ((u64)id[61] << 16);
        if (dev.sectors == 0) { nports--; continue; }
        kstrcpy(dev.name, "ahci");
        dev.name[4] = (char)('0' + idx); dev.name[5] = 0;
        dev.ctx = (void *)(uintptr_t)idx;
        dev.read = ahci_read; dev.write = ahci_write; dev.flush = ahci_flush;
        blk_register(&dev);
        serial_write("[ahci] port "); { char b[8]; kutoa(n, b, 10); serial_write(b); }
        serial_write(": "); serial_write(dev.model);
        blk_log_u64(" sectors=", dev.sectors);
    }
}

void ahci_init(void) {
    for (u32 i = 0; i < pci_device_count(); i++) {
        pci_device_t *d = pci_device_get(i);
        if (d->class_code == 0x01 && d->subclass == 0x06 && d->prog_if == 0x01) {
            blk_log("[ahci] controller found\n");
            ahci_probe_hba(d);
            pci_claim(d, "AHCI storage");
        }
    }
}
