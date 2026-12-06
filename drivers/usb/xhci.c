/* =============================================================================
 * CareOS - drivers/usb/xhci.c
 * xHCI host controller driver (polled, no interrupts), root-port enumeration,
 * USB HID boot keyboard/mouse (+ QEMU usb-tablet) and bulk-only mass storage.
 *
 * Design notes
 *  - Physical memory < 4 GiB is identity mapped, so static buffers are DMA
 *    addresses directly (same trick the e1000 driver uses).
 *  - The event ring is drained by usb_poll_irq() from the PIT interrupt; the
 *    synchronous helpers (commands, control, bulk) call the same poll routine
 *    and wait on completion flags with iteration-count timeouts, so they work
 *    with interrupts on or off.
 *  - No hub support (devices on root ports only) and no hot-plug yet.
 * ============================================================================= */
#include "kernel.h"
#include "usb.h"
#include "blk.h"

/* -- DMA memory ------------------------------------------------------------ */
#define POOL_SZ   (320 * 1024)
static u8 pool[POOL_SZ] __attribute__((aligned(4096)));
static u32 pool_off;
static u8 stor_bounce[32768] __attribute__((aligned(65536)));   /* never crosses 64 KiB */
static u8 ctl_buf[512] __attribute__((aligned(64)));

static void *dma_alloc(u32 size, u32 align) {
    pool_off = (pool_off + align - 1) & ~(align - 1);
    if (pool_off + size > POOL_SZ) return NULL;
    void *p = pool + pool_off; pool_off += size;
    kmemset(p, 0, size);
    return p;
}
#define PHYS(p) ((u64)(uintptr_t)(p))
#define BARRIER() __asm__ volatile("mfence" ::: "memory")

/* -- Registers ------------------------------------------------------------- */
static volatile u8 *cap, *opr, *rtr, *dbr;
static u32 ctxsz = 32, max_slots, max_ports;
static u32 rd32(volatile u8 *b, u32 o) { return *(volatile u32 *)(b + o); }
static void wr32(volatile u8 *b, u32 o, u32 v) { *(volatile u32 *)(b + o) = v; }
static void wr64(volatile u8 *b, u32 o, u64 v) { wr32(b, o, (u32)v); wr32(b, o + 4, (u32)(v >> 32)); }

#define USBCMD 0x00
#define USBSTS 0x04
#define CRCR   0x18
#define DCBAAP 0x30
#define CONFIG 0x38
#define PORTSC(n) (0x400 + 0x10 * ((n) - 1))

/* -- TRBs and rings -------------------------------------------------------- */
typedef struct { u64 param; u32 status; u32 control; } trb_t;
enum { T_NORMAL = 1, T_SETUP = 2, T_DATA = 3, T_STATUS = 4, T_LINK = 6,
       T_CMD_ENABLE_SLOT = 9, T_CMD_ADDR_DEV = 11, T_CMD_CONFIG_EP = 12, T_CMD_EVAL_CTX = 13,
       T_CMD_RESET_EP = 14, T_CMD_SET_DEQ = 16,
       T_EV_XFER = 32, T_EV_CMD = 33, T_EV_PORT = 34 };
#define TRB_TYPE(c) (((c) >> 10) & 0x3F)

typedef struct { trb_t *t; u32 n, enq, cyc; } ring_t;

static void ring_init(ring_t *r, u32 n) {
    r->t = (trb_t *)dma_alloc(n * sizeof(trb_t), n * sizeof(trb_t));   /* size-aligned: no 64K crossing */
    r->n = n; r->enq = 0; r->cyc = 1;
    r->t[n - 1].param = PHYS(r->t);
    r->t[n - 1].control = (T_LINK << 10) | (1u << 1);       /* Toggle Cycle */
}
static u64 ring_push(ring_t *r, u64 param, u32 status, u32 control) {
    trb_t *t = &r->t[r->enq];
    u64 ph = PHYS(t);
    t->param = param; t->status = status;
    BARRIER();
    t->control = control | r->cyc;
    r->enq++;
    if (r->enq == r->n - 1) {
        trb_t *l = &r->t[r->n - 1];
        l->control = (l->control & ~1u) | r->cyc;
        BARRIER();
        r->cyc ^= 1; r->enq = 0;
    }
    return ph;
}
static u64 ring_enq_phys(ring_t *r) { return PHYS(&r->t[r->enq]); }

static ring_t cmd_ring;
static trb_t *ev_ring; static u32 ev_n = 256, ev_deq, ev_cyc = 1;
static u64 *dcbaa;

/* -- Devices --------------------------------------------------------------- */
enum { K_NONE, K_KBD, K_MOUSE, K_TABLET, K_STOR };
typedef struct {
    volatile bool done; volatile u8 code; volatile u32 resid;
} xres_t;
typedef struct {
    bool used; u8 slot, port, speed, kind; u16 mps0, vid, pid;
    u8 *devctx, *inctx;
    ring_t ep[32];
    xres_t x[32];
    /* HID */
    u8 hid_dci; u16 hid_len; u8 *hid_buf; u8 prev[8]; bool hid_dead;
    /* storage */
    u8 in_dci, out_dci; u16 in_mps, out_mps; u8 iface;
} xdev_t;
static xdev_t devs[16];          /* indexed by slot id */

static volatile bool g_up, in_poll;
static volatile struct { bool done; u8 code; u8 slot; } cmd_res;

/* Storage state */
static bool st_ok; static u32 st_sectors; static char st_model[32]; static xdev_t *st_dev; static u32 st_tag = 1;
static volatile u32 st_lock;

/* -- Software keyboard auto-repeat state ----------------------------------- */
static u16 rep_code; static u32 rep_next; static bool rep_on;

static u32 now_ms(void) { return timer_ms(); }

/* -- HID usage -> set-1 scancode (0xE000 flag = E0-prefixed) --------------- */
static const u16 hid2sc[0x66] = {
    [0x04]=0x1E,[0x05]=0x30,[0x06]=0x2E,[0x07]=0x20,[0x08]=0x12,[0x09]=0x21,[0x0A]=0x22,[0x0B]=0x23,
    [0x0C]=0x17,[0x0D]=0x24,[0x0E]=0x25,[0x0F]=0x26,[0x10]=0x32,[0x11]=0x31,[0x12]=0x18,[0x13]=0x19,
    [0x14]=0x10,[0x15]=0x13,[0x16]=0x1F,[0x17]=0x14,[0x18]=0x16,[0x19]=0x2F,[0x1A]=0x11,[0x1B]=0x2D,
    [0x1C]=0x15,[0x1D]=0x2C,
    [0x1E]=0x02,[0x1F]=0x03,[0x20]=0x04,[0x21]=0x05,[0x22]=0x06,[0x23]=0x07,[0x24]=0x08,[0x25]=0x09,
    [0x26]=0x0A,[0x27]=0x0B,
    [0x28]=0x1C,[0x29]=0x01,[0x2A]=0x0E,[0x2B]=0x0F,[0x2C]=0x39,[0x2D]=0x0C,[0x2E]=0x0D,[0x2F]=0x1A,
    [0x30]=0x1B,[0x31]=0x2B,[0x32]=0x2B,[0x33]=0x27,[0x34]=0x28,[0x35]=0x29,[0x36]=0x33,[0x37]=0x34,
    [0x38]=0x35,[0x39]=0x3A,
    [0x3A]=0x3B,[0x3B]=0x3C,[0x3C]=0x3D,[0x3D]=0x3E,[0x3E]=0x3F,[0x3F]=0x40,[0x40]=0x41,[0x41]=0x42,
    [0x42]=0x43,[0x43]=0x44,[0x44]=0x57,[0x45]=0x58,
    [0x47]=0x46,
    [0x49]=0xE052,[0x4A]=0xE047,[0x4B]=0xE049,[0x4C]=0xE053,[0x4D]=0xE04F,[0x4E]=0xE051,
    [0x4F]=0xE04D,[0x50]=0xE04B,[0x51]=0xE050,[0x52]=0xE048,
    [0x53]=0x45,[0x54]=0xE035,[0x55]=0x37,[0x56]=0x4A,[0x57]=0x4E,[0x58]=0xE01C,
    [0x59]=0x4F,[0x5A]=0x50,[0x5B]=0x51,[0x5C]=0x4B,[0x5D]=0x4C,[0x5E]=0x4D,[0x5F]=0x47,[0x60]=0x48,
    [0x61]=0x49,[0x62]=0x52,[0x63]=0x53,[0x64]=0x56,
};
static void emit_sc(u16 code, bool release) {
#ifdef CAREOS_USB_TEST
    { char b[12]; serial_write("[usbtest] key "); kutoa(code, b, 16); serial_write(b); serial_write(release ? " up\n" : " down\n"); }
#endif
    if (code & 0xE000) keyboard_feed_scancode(0xE0);
    keyboard_feed_scancode((u8)((code & 0x7F) | (release ? 0x80 : 0)));
}

static void kbd_report(xdev_t *d, const u8 *r) {
    static const u16 modsc[8] = { 0x1D, 0x2A, 0x38, 0xE05B, 0xE01D, 0x36, 0xE038, 0xE05C };
    u8 dm = (u8)(d->prev[0] ^ r[0]);
    for (int i = 0; i < 8; i++)
        if (dm & (1u << i)) emit_sc(modsc[i], !(r[0] & (1u << i)));
    for (int i = 2; i < 8; i++) {                 /* released keys */
        u8 k = d->prev[i]; if (k < 4) continue;
        bool still = false; for (int j = 2; j < 8; j++) if (r[j] == k) still = true;
        if (!still && k < 0x66 && hid2sc[k]) {
            emit_sc(hid2sc[k], true);
            if (rep_on && rep_code == hid2sc[k]) rep_on = false;
        }
    }
    for (int i = 2; i < 8; i++) {                 /* pressed keys */
        u8 k = r[i]; if (k < 4) continue;
        bool was = false; for (int j = 2; j < 8; j++) if (d->prev[j] == k) was = true;
        if (!was && k < 0x66 && hid2sc[k]) {
            emit_sc(hid2sc[k], false);
            rep_code = hid2sc[k]; rep_on = true; rep_next = now_ms() + 500;
        }
    }
    for (int i = 0; i < 8; i++) d->prev[i] = r[i];
}

static void hid_report(xdev_t *d, u32 len) {
    const u8 *r = d->hid_buf;
#ifdef CAREOS_USB_TEST
    if (d->kind != K_KBD) { char b[12]; serial_write("[usbtest] ptr btn="); kutoa(r[0], b, 16); serial_write(b); serial_write(" b1="); kutoa(r[1], b, 16); serial_write(b); serial_write(" b2="); kutoa(r[2], b, 16); serial_write(b); serial_write("\n"); }
#endif
    if (d->kind == K_KBD && len >= 8) kbd_report(d, r);
    else if (d->kind == K_MOUSE && len >= 3) mouse_inject((i8)r[1], (i8)r[2], r[0], len >= 4 ? (i8)r[3] : 0);
    else if (d->kind == K_TABLET && len >= 5)
        mouse_inject_abs((u32)(r[1] | (r[2] << 8)) & 0x7FFF, (u32)(r[3] | (r[4] << 8)) & 0x7FFF, r[0], len >= 6 ? (i8)r[5] : 0);
}

static void hid_queue(xdev_t *d) {
    ring_t *r = &d->ep[d->hid_dci];
    ring_push(r, PHYS(d->hid_buf), d->hid_len, (T_NORMAL << 10) | (1u << 5));   /* IOC */
    BARRIER();
    wr32(dbr, d->slot * 4, d->hid_dci);
}

/* -- Event ring ------------------------------------------------------------ */
static void handle_event(trb_t *e) {
    u32 type = TRB_TYPE(e->control);
    if (type == T_EV_CMD) {
        cmd_res.code = (u8)(e->status >> 24);
        cmd_res.slot = (u8)(e->control >> 24);
        BARRIER();
        cmd_res.done = true;
    } else if (type == T_EV_XFER) {
        u32 slot = e->control >> 24, ep = (e->control >> 16) & 0x1F;
#ifdef CAREOS_USB_TEST
    { char b[12]; serial_write("[usbtest] xfer ev slot="); kutoa(slot,b,10); serial_write(b); serial_write(" ep="); kutoa(ep,b,10); serial_write(b); serial_write(" code="); kutoa(e->status>>24,b,10); serial_write(b); serial_write("\n"); }
#endif
        if (slot >= 16 || ep == 0 || !devs[slot].used) return;
        xdev_t *d = &devs[slot];
        u8 code = (u8)(e->status >> 24);
        u32 resid = e->status & 0xFFFFFF;
        if ((d->kind == K_KBD || d->kind == K_MOUSE || d->kind == K_TABLET) && ep == d->hid_dci) {
            if (code == 1 || code == 13) { hid_report(d, d->hid_len - resid); hid_queue(d); }
            else d->hid_dead = true;      /* stall/error: stop polling this device */
            return;
        }
        d->x[ep].code = code; d->x[ep].resid = resid;
        BARRIER();
        d->x[ep].done = true;
    }
}

static void xhci_poll(void) {
    if (in_poll || !ev_ring) return;
    in_poll = true;
    bool any = false;
    for (;;) {
        trb_t *e = &ev_ring[ev_deq];
        if ((e->control & 1) != ev_cyc) break;
        BARRIER();
        handle_event(e);
        if (++ev_deq == ev_n) { ev_deq = 0; ev_cyc ^= 1; }
        any = true;
    }
    if (any) wr64(rtr, 0x20 + 0x18, PHYS(&ev_ring[ev_deq]) | 8);   /* ERDP, clear EHB */
    in_poll = false;
}

void usb_poll_irq(void) {
    if (!g_up) return;
    xhci_poll();
    if (rep_on && (i32)(now_ms() - rep_next) >= 0) {       /* typematic repeat */
        emit_sc(rep_code, false);
        rep_next = now_ms() + 33;
    }
}

/* -- Waiting helpers ------------------------------------------------------- */
static bool wait_flag(volatile bool *f, u32 iters) {
    for (u32 i = 0; i < iters; i++) {
        xhci_poll();
        if (*f) return true;
        inb(0x80);
    }
    return false;
}

static int cmd_submit(u64 param, u32 status, u32 control, u8 *slot_out) {
    cmd_res.done = false;
    ring_push(&cmd_ring, param, status, control);
    BARRIER();
    wr32(dbr, 0, 0);
    if (!wait_flag(&cmd_res.done, 3000000)) { serial_write("[xhci] command timeout\n"); return -1; }
    if (slot_out) *slot_out = cmd_res.slot;
    return cmd_res.code;     /* 1 == success */
}

static bool xfer_wait(xdev_t *d, u32 ep, u32 iters) {
    if (!wait_flag(&d->x[ep].done, iters)) { serial_write("[xhci] transfer timeout\n"); return false; }
    return true;
}

static int ctrl_xfer(xdev_t *d, u8 bm, u8 req, u16 val, u16 idx, u16 len, bool in) {
    ring_t *r = &d->ep[1];
    d->x[1].done = false;
    u64 setup = (u64)bm | ((u64)req << 8) | ((u64)val << 16) | ((u64)idx << 32) | ((u64)len << 48);
    u32 trt = len ? (in ? 3u : 2u) : 0u;
    ring_push(r, setup, 8, (T_SETUP << 10) | (1u << 6) | (trt << 16));
    if (len) ring_push(r, PHYS(ctl_buf), len, (T_DATA << 10) | (in ? (1u << 16) : 0));
    ring_push(r, 0, 0, (T_STATUS << 10) | (1u << 5) | ((len && in) ? 0 : (1u << 16)));
    BARRIER();
    wr32(dbr, d->slot * 4, 1);
    if (!xfer_wait(d, 1, 2000000)) return -1;
    u8 c = d->x[1].code;
    return (c == 1 || c == 13) ? 0 : -(int)c;
}

static int bulk_xfer(xdev_t *d, u8 dci, void *buf, u32 len) {
    d->x[dci].done = false;
    ring_push(&d->ep[dci], PHYS(buf), len, (T_NORMAL << 10) | (1u << 5));
    BARRIER();
    wr32(dbr, d->slot * 4, dci);
    if (!xfer_wait(d, dci, 6000000)) return -1;
    u8 c = d->x[dci].code;
    return (c == 1 || c == 13) ? 0 : -(int)c;
}

/* After a STALL: Reset Endpoint, move the dequeue pointer past the dead TD and
 * CLEAR_FEATURE(ENDPOINT_HALT) at the device. */
static void ep_recover(xdev_t *d, u8 dci) {
    cmd_submit(0, 0, (T_CMD_RESET_EP << 10) | ((u32)dci << 16) | ((u32)d->slot << 24), NULL);
    ring_t *r = &d->ep[dci];
    cmd_submit(ring_enq_phys(r) | r->cyc, 0, (T_CMD_SET_DEQ << 10) | ((u32)dci << 16) | ((u32)d->slot << 24), NULL);
    u8 addr = (u8)((dci >> 1) | ((dci & 1) ? 0x80 : 0));
    ctrl_xfer(d, 0x02, 1, 0, addr, 0, false);
}

/* -- Context helpers ------------------------------------------------------- */
static u8 *ctx_at(u8 *base, u32 idx) { return base + idx * ctxsz; }

static u32 ilog2u(u32 v) { u32 r = 0; while (v > 1) { v >>= 1; r++; } return r; }

static int cfg_endpoint(xdev_t *d, u8 dci, u8 type, u16 mps, u8 burst, u8 interval, u16 avg) {
    ring_init(&d->ep[dci], 64);
    u32 *ic = (u32 *)d->inctx;
    kmemset(d->inctx, 0, 4096);
    /* copy slot context from the device (output) context */
    u32 *sc = (u32 *)ctx_at(d->inctx, 1);
    kmemcpy(sc, d->devctx, ctxsz);
    ic[1] = 1u | (1u << dci);
    u32 ents = sc[0] >> 27;
    if (dci > ents) ents = dci;
    sc[0] = (sc[0] & 0x07FFFFFF) | (ents << 27);
    u32 *ec = (u32 *)ctx_at(d->inctx, dci + 1);
    ec[0] = (u32)interval << 16;
    ec[1] = (3u << 1) | ((u32)type << 3) | ((u32)burst << 8) | ((u32)mps << 16);
    u64 deq = PHYS(d->ep[dci].t) | 1;
    ec[2] = (u32)deq; ec[3] = (u32)(deq >> 32);
    ec[4] = avg | (type == 7 ? ((u32)avg << 16) : 0);
    BARRIER();
    return cmd_submit(PHYS(d->inctx), 0, (T_CMD_CONFIG_EP << 10) | ((u32)d->slot << 24), NULL);
}

/* -- Enumeration ----------------------------------------------------------- */
static int get_desc(xdev_t *d, u8 type, u8 idx, u16 len) {
    return ctrl_xfer(d, 0x80, 6, (u16)((type << 8) | idx), 0, len, true);
}

static void ascii_copy(char *dst, const u8 *src, u32 n, u32 cap_) {
    u32 j = 0;
    for (u32 i = 0; i < n && j + 1 < cap_; i++) if (src[i] >= 32 && src[i] < 127) dst[j++] = (char)src[i];
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = 0;
}

static void storage_setup(xdev_t *d);

static void setup_device(u32 port, u32 speed) {
    u8 slot = 0;
    if (cmd_submit(0, 0, (T_CMD_ENABLE_SLOT << 10), &slot) != 1 || slot == 0 || slot >= 16) {
        serial_write("[xhci] enable slot failed\n"); return;
    }
    xdev_t *d = &devs[slot];
    kmemset(d, 0, sizeof(*d));
    d->used = true; d->slot = slot; d->port = (u8)port; d->speed = (u8)speed;
    d->devctx = (u8 *)dma_alloc(4096, 4096);
    d->inctx = (u8 *)dma_alloc(4096, 4096);
    if (!d->devctx || !d->inctx) { serial_write("[xhci] out of DMA pool\n"); d->used = false; return; }
    ring_init(&d->ep[1], 64);
    dcbaa[slot] = PHYS(d->devctx);

    d->mps0 = speed == 4 ? 512 : speed == 3 ? 64 : 8;   /* FS/LS: fix up after the first 8 bytes */
    u32 *ic = (u32 *)d->inctx;
    ic[1] = 3;                                         /* A0 | A1 */
    u32 *sc = (u32 *)ctx_at(d->inctx, 1);
    sc[0] = ((u32)speed << 20) | (1u << 27);
    sc[1] = (u32)port << 16;
    u32 *ec = (u32 *)ctx_at(d->inctx, 2);
    ec[1] = (3u << 1) | (4u << 3) | ((u32)d->mps0 << 16);
    u64 deq = PHYS(d->ep[1].t) | 1;
    ec[2] = (u32)deq; ec[3] = (u32)(deq >> 32);
    ec[4] = 8;
    BARRIER();
    int rc = cmd_submit(PHYS(d->inctx), 0, (T_CMD_ADDR_DEV << 10) | ((u32)slot << 24), NULL);
    if (rc != 1) { serial_write("[xhci] address device failed\n"); d->used = false; return; }

    if (get_desc(d, 1, 0, 8) != 0) { serial_write("[xhci] get descriptor(8) failed\n"); d->used = false; return; }
    u8 b0 = ctl_buf[7];
    u16 real = speed >= 4 ? (u16)(1u << (b0 > 15 ? 9 : b0)) : b0;
    if (real && real != d->mps0) {                     /* Evaluate Context: new EP0 max packet size */
        d->mps0 = real;
        kmemset(d->inctx, 0, 4096);
        ic[1] = 2;                                     /* A1 only */
        ec = (u32 *)ctx_at(d->inctx, 2);
        ec[1] = (3u << 1) | (4u << 3) | ((u32)real << 16);
        BARRIER();
        cmd_submit(PHYS(d->inctx), 0, (T_CMD_EVAL_CTX << 10) | ((u32)slot << 24), NULL);
    }
    if (get_desc(d, 1, 0, 18) != 0) { serial_write("[xhci] get descriptor(18) failed\n"); d->used = false; return; }
    d->vid = (u16)(ctl_buf[8] | (ctl_buf[9] << 8)); d->pid = (u16)(ctl_buf[10] | (ctl_buf[11] << 8));
    u8 dev_class = ctl_buf[4];
    char b[16];
    serial_write("[usb] port "); kutoa(port, b, 10); serial_write(b);
    serial_write(" speed "); kutoa(speed, b, 10); serial_write(b);
    serial_write(" vid:pid "); kutoa(d->vid, b, 16); serial_write(b); serial_write(":"); kutoa(d->pid, b, 16); serial_write(b);
    serial_write(" class "); kutoa(dev_class, b, 16); serial_write(b); serial_write("\n");

    if (get_desc(d, 2, 0, 9) != 0) { d->used = false; return; }
    u16 total = (u16)(ctl_buf[2] | (ctl_buf[3] << 8));
    u8 cfgval = ctl_buf[5];
    if (total > sizeof(ctl_buf)) total = sizeof(ctl_buf);
    if (get_desc(d, 2, 0, total) != 0) { d->used = false; return; }

    /* Walk the configuration for a usable interface. */
    u8 kind = K_NONE, iface = 0;
    u8 ep_in = 0, ep_out = 0; u16 mps_in = 0, mps_out = 0; u8 intv = 0, burst_in = 0, burst_out = 0;
    bool cur_ok = false; u8 last_ep_dir = 0;
    for (u32 i = 0; i + 2 <= total && ctl_buf[i] >= 2; i += ctl_buf[i]) {
        const u8 *p = &ctl_buf[i];
        if (p[1] == 4 && p[0] >= 9) {
            cur_ok = false;
            if (kind != K_NONE) break;                 /* already picked one interface */
            if (p[3] != 0) continue;                   /* alternate setting */
            if (p[5] == 3 && p[6] == 1 && p[7] == 1) { kind = K_KBD; cur_ok = true; }
            else if (p[5] == 3 && p[6] == 1 && p[7] == 2) { kind = K_MOUSE; cur_ok = true; }
            else if (p[5] == 3 && d->vid == 0x0627 && d->pid == 0x0001) { kind = K_TABLET; cur_ok = true; }
            else if (p[5] == 8 && p[6] == 6 && p[7] == 0x50) { kind = K_STOR; cur_ok = true; }
            if (cur_ok) iface = p[2];
        } else if (p[1] == 5 && p[0] >= 7 && cur_ok) {
            u8 addr = p[2], attr = p[3] & 3; u16 mps = (u16)(p[4] | ((p[5] & 7) << 8));
            last_ep_dir = (addr & 0x80) ? 1 : 2;
            if (kind == K_STOR && attr == 2) {
                if (addr & 0x80) { ep_in = addr; mps_in = mps; } else { ep_out = addr; mps_out = mps; }
            } else if (kind != K_STOR && attr == 3 && (addr & 0x80) && !ep_in) {
                ep_in = addr; mps_in = mps; intv = p[6];
            } else last_ep_dir = 0;
        } else if (p[1] == 0x30 && p[0] >= 6 && cur_ok) {
            if (last_ep_dir == 1) burst_in = p[2]; else if (last_ep_dir == 2) burst_out = p[2];
        }
    }
    if (kind == K_NONE) { serial_write("[usb]   no supported interface (hub/other); ignored\n"); return; }

    if (ctrl_xfer(d, 0x00, 9, cfgval, 0, 0, false) != 0) { serial_write("[usb] set_configuration failed\n"); return; }
    d->kind = kind; d->iface = iface;

    if (kind == K_STOR) {
        if (!ep_in || !ep_out) return;
        d->in_dci = (u8)(((ep_in & 15) << 1) | 1); d->out_dci = (u8)((ep_out & 15) << 1);
        d->in_mps = mps_in; d->out_mps = mps_out;
        if (cfg_endpoint(d, d->out_dci, 2, mps_out, burst_out, 0, mps_out) != 1 ||
            cfg_endpoint(d, d->in_dci, 6, mps_in, burst_in, 0, mps_in) != 1) {
            serial_write("[usb] configure endpoints failed\n"); return;
        }
        storage_setup(d);
        return;
    }
    /* HID */
    if (!ep_in) return;
    d->hid_dci = (u8)(((ep_in & 15) << 1) | 1);
    d->hid_len = mps_in > 64 ? 64 : mps_in;
    if (kind == K_KBD && d->hid_len < 8) d->hid_len = 8;
    d->hid_buf = (u8 *)dma_alloc(64, 64);
    u32 xi;
    if (speed >= 3) xi = intv ? intv - 1u : 0u;
    else { u32 f = (u32)(intv ? intv : 1) * 8u; xi = ilog2u(f); if (xi < 3) xi = 3; if (xi > 10) xi = 10; }
    if (kind != K_TABLET) ctrl_xfer(d, 0x21, 0x0B, 0, iface, 0, false);   /* SET_PROTOCOL(boot) */
    ctrl_xfer(d, 0x21, 0x0A, 0, iface, 0, false);                         /* SET_IDLE(0) */
    if (cfg_endpoint(d, d->hid_dci, 7, mps_in, burst_in, (u8)xi, mps_in) != 1) {
        serial_write("[usb] configure HID endpoint failed\n"); return;
    }
    hid_queue(d);
    serial_write(kind == K_KBD ? "[usb]   HID keyboard ready\n" : kind == K_MOUSE ? "[usb]   HID mouse ready\n" : "[usb]   HID tablet ready\n");
}

/* -- Mass storage (bulk-only transport) ------------------------------------ */
typedef struct { u32 sig, tag, len; u8 flags, lun, cblen; u8 cb[16]; } __attribute__((packed)) cbw_t;
typedef struct { u32 sig, tag, resid; u8 status; } __attribute__((packed)) csw_t;
static cbw_t cbw_buf __attribute__((aligned(64)));
static csw_t csw_buf __attribute__((aligned(64)));

static int bot_cmd(xdev_t *d, const u8 *cb, u8 cblen, void *data, u32 len, bool in) {
    kmemset(&cbw_buf, 0, sizeof(cbw_buf));
    cbw_buf.sig = 0x43425355; cbw_buf.tag = st_tag++; cbw_buf.len = len;
    cbw_buf.flags = in ? 0x80 : 0; cbw_buf.cblen = cblen;
    kmemcpy(cbw_buf.cb, cb, cblen);
    if (bulk_xfer(d, d->out_dci, &cbw_buf, 31) != 0) { ep_recover(d, d->out_dci); return -1; }
    if (len) {
        u8 dci = in ? d->in_dci : d->out_dci;
        if (bulk_xfer(d, dci, data, len) != 0) { ep_recover(d, dci); }
    }
    int rc = bulk_xfer(d, d->in_dci, &csw_buf, 13);
    if (rc != 0) { ep_recover(d, d->in_dci); rc = bulk_xfer(d, d->in_dci, &csw_buf, 13); }
    if (rc != 0) return -2;
    if (csw_buf.sig != 0x53425355 || csw_buf.tag != cbw_buf.tag) return -3;
    return csw_buf.status;      /* 0 = good, 1 = failed, 2 = phase error */
}

static void storage_setup(xdev_t *d) {
    u8 cb[16]; kmemset(cb, 0, 16);
    cb[0] = 0x12; cb[4] = 36;                                  /* INQUIRY */
    kmemset(stor_bounce, 0, 64);
    if (bot_cmd(d, cb, 6, stor_bounce, 36, true) == 0) {
        ascii_copy(st_model, stor_bounce + 8, 24, sizeof(st_model));
    } else kmemcpy(st_model, "USB disk", 9);
    for (int t = 0; t < 10; t++) {
        kmemset(cb, 0, 16);                                    /* TEST UNIT READY */
        if (bot_cmd(d, cb, 6, NULL, 0, false) == 0) break;
        kmemset(cb, 0, 16); cb[0] = 0x03; cb[4] = 18;          /* REQUEST SENSE */
        bot_cmd(d, cb, 6, stor_bounce, 18, true);
        for (u32 i = 0; i < 200000; i++) inb(0x80);
    }
    kmemset(cb, 0, 16); cb[0] = 0x25;                          /* READ CAPACITY(10) */
    if (bot_cmd(d, cb, 10, stor_bounce, 8, true) != 0) { serial_write("[usb] read capacity failed\n"); return; }
    u32 last = ((u32)stor_bounce[0] << 24) | ((u32)stor_bounce[1] << 16) | ((u32)stor_bounce[2] << 8) | stor_bounce[3];
    u32 bs = ((u32)stor_bounce[4] << 24) | ((u32)stor_bounce[5] << 16) | ((u32)stor_bounce[6] << 8) | stor_bounce[7];
    if (bs != 512) { serial_write("[usb] storage block size != 512, unsupported\n"); return; }
    st_sectors = last + 1; st_dev = d; st_ok = true;
    char b[16];
    serial_write("[usb]   mass storage: "); serial_write(st_model);
    serial_write(", sectors="); kutoa(st_sectors, b, 10); serial_write(b); serial_write("\n");
}

bool usbstor_present(void) { return st_ok; }
u32  usbstor_sectors(void) { return st_sectors; }
const char *usbstor_model(void) { return st_model; }

static int stor_rw(u32 lba, u32 count, void *buf, bool write) {
    if (!st_ok) return -1;
    while (__sync_lock_test_and_set(&st_lock, 1)) __asm__ volatile("pause");
    int rc = 0;
    u8 *p = (u8 *)buf;
    while (count && rc == 0) {
        u32 n = count > 64 ? 64 : count;
        u8 cb[16]; kmemset(cb, 0, 16);
        cb[0] = write ? 0x2A : 0x28;
        cb[2] = (u8)(lba >> 24); cb[3] = (u8)(lba >> 16); cb[4] = (u8)(lba >> 8); cb[5] = (u8)lba;
        cb[7] = (u8)(n >> 8); cb[8] = (u8)n;
        if (write) kmemcpy(stor_bounce, p, n * 512);
        int r = bot_cmd(st_dev, cb, 10, stor_bounce, n * 512, !write);
        if (r != 0) { rc = -1; break; }
        if (!write) kmemcpy(p, stor_bounce, n * 512);
        p += n * 512; lba += n; count -= n;
    }
    __sync_lock_release(&st_lock);
    return rc;
}
int usbstor_read(u32 lba, u32 count, void *buf) { return stor_rw(lba, count, buf, false); }
int usbstor_write(u32 lba, u32 count, const void *buf) { return stor_rw(lba, count, (void *)buf, true); }

/* Block-registry glue (storage-smp): exposes the USB disk to blk_* users. */
static int usb_blk_read (void *c, u64 lba, u32 n, void *buf)       { (void)c; return usbstor_read((u32)lba, n, buf); }
static int usb_blk_write(void *c, u64 lba, u32 n, const void *buf) { (void)c; return usbstor_write((u32)lba, n, buf); }
static void usb_blk_register(void) {
    /* Only as a secondary device: blk_primary() is device 0 and backs ext2/home,
     * so never let a removable stick become the system disk by accident. */
    if (!st_ok || !ata_is_present()) {
        if (st_ok) serial_write("[usb] no internal disk: USB disk left out of the block registry (use usbstor_*)\n");
        return;
    }
    blk_dev_t d; kmemset(&d, 0, sizeof d);
    kstrncpy(d.name, "usb0", sizeof d.name - 1);
    kstrncpy(d.model, st_model, sizeof d.model - 1);
    d.sectors = st_sectors;
    d.read = usb_blk_read; d.write = usb_blk_write; d.flush = NULL;
    if (blk_register(&d) >= 0) serial_write("[usb] registered usb0 in block registry\n");
}

/* -- Controller bring-up --------------------------------------------------- */
static void scan_ports(void) {
    for (u32 n = 1; n <= max_ports; n++) {
        u32 sc = rd32(opr, PORTSC(n));
        if (!(sc & 1)) continue;                                   /* no device */
        if (!(sc & 2)) {                                           /* not enabled -> reset */
            wr32(opr, PORTSC(n), (sc & 0x0E00C200) | (1u << 4) | 0x00FE0000);
            for (u32 i = 0; i < 2000000; i++) { if (rd32(opr, PORTSC(n)) & (1u << 21)) break; inb(0x80); }
            sc = rd32(opr, PORTSC(n));
            wr32(opr, PORTSC(n), (sc & 0x0E00C200) | 0x00FE0000);  /* ack change bits */
            if (!(sc & 2)) continue;
        } else wr32(opr, PORTSC(n), (sc & 0x0E00C200) | 0x00FE0000);
        sc = rd32(opr, PORTSC(n));
        for (u32 i = 0; i < 100000; i++) inb(0x80);               /* settle */
        setup_device(n, (sc >> 10) & 0xF);
    }
}

void usb_quiesce(void) {
    if (!cap || !opr) return;
    g_up = false;
    wr32(opr, USBCMD, rd32(opr, USBCMD) & ~1u);
    for (u32 i = 0; i < 200000 && !(rd32(opr, USBSTS) & 1); i++) inb(0x80);
    wr32(opr, USBCMD, rd32(opr, USBCMD) | 2u);                   /* HCRST: stop all DMA */
    for (u32 i = 0; i < 200000 && (rd32(opr, USBCMD) & 2); i++) inb(0x80);
}

bool usb_available(void) { return g_up; }
u32 usb_device_count(void) { u32 n = 0; for (u32 i = 1; i < 16; i++) if (devs[i].used && devs[i].kind) n++; return n; }

void usb_init(void) {
    pci_device_t *pd = NULL;
    for (u32 i = 0; i < pci_device_count(); i++) {
        pci_device_t *p = pci_device_get(i);
        if (p && p->class_code == 0x0C && p->subclass == 0x03 && p->prog_if == 0x30) { pd = p; break; }
    }
    if (!pd) { serial_write("[xhci] no xHCI controller\n"); return; }
    u32 bar = pd->bar[0];
    u64 base = bar & ~0xFu;
    if (((bar >> 1) & 3) == 2) base |= (u64)pd->bar[1] << 32;
    if (!base || base >= 0x100000000ULL) { serial_write("[xhci] BAR unusable\n"); return; }
    u32 cmd = pci_read16(pd->bus, pd->device, pd->function, 0x04);
    pci_write32(pd->bus, pd->device, pd->function, 0x04, (cmd | 0x6) & 0xFFFF);   /* mem + bus master */
    paging_map_mmio((u32)base, 0x10000);
    pci_claim(pd, "xHCI USB");
    cap = (volatile u8 *)(uintptr_t)base;
    u32 caplen = cap[0];
    u32 hcs1 = rd32(cap, 4), hcs2 = rd32(cap, 8), hcc = rd32(cap, 0x10);
    opr = cap + caplen; rtr = cap + (rd32(cap, 0x18) & ~0x1Fu); dbr = cap + (rd32(cap, 0x14) & ~3u);
    max_slots = hcs1 & 0xFF; max_ports = hcs1 >> 24; ctxsz = (hcc & 4) ? 64 : 32;
    if (max_slots > 15) max_slots = 15;
    char b[16];
    serial_write("[xhci] controller at 0x"); kutoa((u32)base, b, 16); serial_write(b);
    serial_write(" ver 0x"); kutoa(rd32(cap, 0) >> 16, b, 16); serial_write(b);
    serial_write(" ports="); kutoa(max_ports, b, 10); serial_write(b);
    serial_write(" slots="); kutoa(hcs1 & 0xFF, b, 10); serial_write(b); serial_write("\n");

    /* BIOS -> OS ownership handoff (USB Legacy Support capability). */
    u32 xecp = (hcc >> 16) & 0xFFFF;
    for (u32 guard = 0; xecp && guard < 32; guard++) {
        u32 off = xecp * 4, v = rd32(cap, off);
        if ((v & 0xFF) == 1) {
            wr32(cap, off, v | (1u << 24));
            for (u32 i = 0; i < 1000000 && (rd32(cap, off) & (1u << 16)); i++) inb(0x80);
            wr32(cap, off + 4, 0);                                  /* disable SMIs */
        }
        u32 nx = (v >> 8) & 0xFF;
        if (!nx) break;
        xecp += nx;
    }

    /* Halt + reset. */
    wr32(opr, USBCMD, rd32(opr, USBCMD) & ~1u);
    for (u32 i = 0; i < 1000000 && !(rd32(opr, USBSTS) & 1); i++) inb(0x80);
    wr32(opr, USBCMD, 2u);
    for (u32 i = 0; i < 1000000 && ((rd32(opr, USBCMD) & 2) || (rd32(opr, USBSTS) & (1u << 11))); i++) inb(0x80);
    if (rd32(opr, USBSTS) & (1u << 11)) { serial_write("[xhci] reset timeout\n"); return; }

    wr32(opr, CONFIG, max_slots);
    dcbaa = (u64 *)dma_alloc(4096, 4096);
    u32 nsp = (((hcs2 >> 21) & 0x1F) << 5) | ((hcs2 >> 27) & 0x1F);
    if (nsp) {
        u64 *arr = (u64 *)dma_alloc(nsp * 8, 64);
        if (!arr) { serial_write("[xhci] no memory for scratchpad\n"); return; }
        for (u32 i = 0; i < nsp; i++) {
            u32 f = pmm_alloc_frame();
            if (f == (u32)~0u) { serial_write("[xhci] scratchpad alloc failed\n"); return; }
            u64 a = (u64)f * 4096;
            kmemset((void *)(uintptr_t)a, 0, 4096);
            arr[i] = a;
        }
        dcbaa[0] = PHYS(arr);
    }
    wr64(opr, DCBAAP, PHYS(dcbaa));
    ring_init(&cmd_ring, 256);
    wr64(opr, CRCR, PHYS(cmd_ring.t) | 1);

    ev_ring = (trb_t *)dma_alloc(ev_n * sizeof(trb_t), 4096);
    u64 *erst = (u64 *)dma_alloc(16, 64);
    erst[0] = PHYS(ev_ring); erst[1] = ev_n;
    wr32(rtr, 0x20 + 0x08, 1);                                      /* ERSTSZ */
    wr64(rtr, 0x20 + 0x18, PHYS(ev_ring));                          /* ERDP   */
    wr64(rtr, 0x20 + 0x10, PHYS(erst));                             /* ERSTBA */
    wr32(opr, USBCMD, 1u);                                          /* run (no INTE: polled) */
    for (u32 i = 0; i < 1000000 && (rd32(opr, USBSTS) & 1); i++) inb(0x80);
    g_up = true;
    scan_ports();
    usb_blk_register();
    serial_write("[xhci] up: "); kutoa(usb_device_count(), b, 10); serial_write(b); serial_write(" usable device(s)\n");
}
