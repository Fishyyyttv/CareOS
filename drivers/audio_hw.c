/* =============================================================================
 * CareOS - drivers/audio_hw.c
 * Hardware backends: Intel HDA and ICH AC97.  Both run a cyclic DMA ring of
 * AUDIO_RING_FRAMES stereo s16 frames at 48 kHz; the mixer (kernel/audio.c)
 * keeps ahead of audio_hw_position().  No interrupts: polled from timer tick.
 * ============================================================================= */
#include "kernel.h"
#include "audio_mixer.h"

static audio_backend_t g_kind = AUDIO_BACKEND_NONE;
audio_backend_t audio_hw_kind(void) { return g_kind; }

static void alog(const char *a, u32 v) {
    char b[12]; serial_write(a); kutoa(v, b, 16); serial_write(b); serial_write("\n");
}
static bool wait_for(volatile u32 *reg, u32 mask, u32 want, u32 ms) {
    u32 t = timer_ms();
    while ((u32)(timer_ms() - t) <= ms) {
        if ((*reg & mask) == want) return true;
        __asm__ volatile ("pause");
    }
    return (*reg & mask) == want;
}

/* ───────────────────────────── Intel HDA ─────────────────────────────────── */
static volatile u8 *hda;
static u32  hda_sd;                 /* output stream descriptor offset */
static u32  hda_cad;
#define R8(o)   (*(volatile u8  *)(hda + (o)))
#define R16(o)  (*(volatile u16 *)(hda + (o)))
#define R32(o)  (*(volatile u32 *)(hda + (o)))

static u32 corb[256] __attribute__((aligned(128)));
static u32 rirb[512] __attribute__((aligned(128)));   /* 256 x 64-bit */
static struct { u64 addr; u32 len; u32 ioc; } hda_bdl[4] __attribute__((aligned(128)));
static u16 corb_wp, rirb_rp; static bool use_icw;

static bool hda_cmd(u32 cad, u32 nid, u32 verb, u32 payload, u32 *resp) {
    u32 cmd;
    if (verb >= 0x100) cmd = (cad << 28) | (nid << 20) | (verb << 8) | (payload & 0xFF);
    else               cmd = (cad << 28) | (nid << 20) | (verb << 16) | (payload & 0xFFFF);
    if (use_icw) {
        R16(0x68) = 2;                                     /* clear IRV */
        R32(0x60) = cmd; R16(0x68) = 1;                    /* ICB: send */
        for (u32 t = timer_ms(); (u32)(timer_ms() - t) < 50; ) {
            if (!(R16(0x68) & 1) && (R16(0x68) & 2)) { if (resp) *resp = R32(0x64); return true; }
            __asm__ volatile ("pause");
        }
        return false;
    }
    corb_wp = (corb_wp + 1) & 255;
    ((volatile u32 *)corb)[corb_wp] = cmd; __asm__ volatile ("mfence" ::: "memory");
    R16(0x48) = corb_wp;
    u32 t = timer_ms();
    while ((u32)(timer_ms() - t) < 50) {
        if ((R16(0x58) & 0xFF) != rirb_rp) {
            rirb_rp = (rirb_rp + 1) & 255;
            __asm__ volatile ("mfence" ::: "memory"); if (resp) *resp = ((volatile u32 *)rirb)[rirb_rp * 2];
            return true;
        }
        __asm__ volatile ("pause");
    }
    /* CORB path stalled: switch (sticky) to the Immediate Command interface */
    use_icw = true;
    return hda_cmd(cad, nid, verb, payload, resp);
}
static u32 hda_get(u32 nid, u32 verb, u32 payload) {
    u32 r = 0; hda_cmd(hda_cad, nid, verb, payload, &r); return r;
}
static void hda_set(u32 nid, u32 verb, u32 payload) {
    hda_cmd(hda_cad, nid, verb, payload, NULL);
}

static int hda_conn_list(u32 nid, u32 *out, int max) {
    u32 len = hda_get(nid, 0xF00, 0x0E);
    int n = len & 0x7F; bool lng = len & 0x80;
    int got = 0;
    for (int i = 0; i < n && got < max; ) {
        u32 r = hda_get(nid, 0xF02, (u32)i);
        if (lng) { for (int k = 0; k < 2 && i + k < n && got < max; k++) out[got++] = (r >> (16 * k)) & 0x7FFF; i += 2; }
        else     { for (int k = 0; k < 4 && i + k < n && got < max; k++) out[got++] = (r >> (8 * k)) & 0x7F;  i += 4; }
    }
    return got;
}

static u32 path_nodes[10], path_idx[10];
/* DFS from a node toward an audio-output widget; fills path (pin first). */
static bool hda_find_dac(u32 nid, int depth, u32 *dac) {
    u32 caps = hda_get(nid, 0xF00, 0x09);
    u32 type = (caps >> 20) & 0xF;
    path_nodes[depth] = nid;
    if (type == 0) { *dac = nid; path_nodes[depth + 1] = 0; return true; }
    if (depth >= 6 || (type != 4 && type != 2 && type != 3)) return false;
    u32 conn[16]; int n = hda_conn_list(nid, conn, 16);
    for (int i = 0; i < n; i++) {
        path_idx[depth] = (u32)i;
        if (hda_find_dac(conn[i], depth + 1, dac)) return true;
    }
    return false;
}

static void hda_amp_on(u32 nid, u32 caps, int conn_idx) {
    if (caps & (1u << 2)) {                       /* output amp */
        u32 ac = hda_get(nid, 0xF00, 0x12);
        u32 gain = ac & 0x7F;                     /* 0 dB step */
        hda_set(nid, 0x3, 0xB000 | gain);         /* out, L+R, unmute */
    }
    if (caps & (1u << 1)) {                       /* input amp */
        u32 ac = hda_get(nid, 0xF00, 0x0D);
        u32 gain = ac & 0x7F;
        if (conn_idx < 0) {
            u32 conn[16]; int n = hda_conn_list(nid, conn, 16);
            for (int i = 0; i < n; i++) hda_set(nid, 0x3, 0x7000 | ((u32)i << 8) | gain);
        } else hda_set(nid, 0x3, 0x7000 | ((u32)conn_idx << 8) | gain);
    }
}

static bool hda_setup_codec(u32 cad) {
    hda_cad = cad;
    u32 sub = hda_get(0, 0xF00, 0x04);
    u32 fstart = (sub >> 16) & 0xFF, fcount = sub & 0xFF, afg = 0;
    for (u32 f = fstart; f < fstart + fcount; f++)
        if ((hda_get(f, 0xF00, 0x05) & 0xFF) == 1) { afg = f; break; }
    alog("[audio] hda sub=0x", sub); alog("[audio] hda fgtype=0x", hda_get(fstart, 0xF00, 0x05)); if (!afg) { serial_write("[audio] hda: no AFG\n"); return false; }
    hda_set(afg, 0x705, 0);                       /* D0 */
    timer_wait(5);
    sub = hda_get(afg, 0xF00, 0x04);
    u32 ws = (sub >> 16) & 0xFF, wc = sub & 0xFF;
    u32 best_pin = 0, best_score = 0;
    for (u32 n = ws; n < ws + wc; n++) {
        u32 caps = hda_get(n, 0xF00, 0x09);
        if (((caps >> 20) & 0xF) != 4) continue;
        u32 cfg = hda_get(n, 0xF1C, 0);
        u32 conn = cfg >> 30, dev = (cfg >> 20) & 0xF;
        u32 pcap = hda_get(n, 0xF00, 0x0C); alog("[audio] hda pin nid=0x", n); alog("   cfg=0x", cfg); alog("   pcap=0x", pcap);
        if (conn == 1 || !(pcap & (1u << 4))) continue;      /* not wired / not output */
        u32 score = 0;
        if (dev == 0) score = 4;                  /* line out */
        else if (dev == 1) score = 3;             /* speaker */
        else if (dev == 2) score = 2;             /* headphone */
        else continue;
        if (score > best_score) { best_score = score; best_pin = n; }
    }
    if (!best_pin) { serial_write("[audio] hda: no output pin\n"); return false; }
    u32 dac = 0;
    if (!hda_find_dac(best_pin, 0, &dac)) { serial_write("[audio] hda: no path to DAC\n"); return false; }
    alog("[audio] hda pin=0x", best_pin); alog("[audio] hda dac=0x", dac);
    /* configure each node on the path, pin ... dac */
    int last = 0; while (path_nodes[last + 1]) last++;
    for (int i = 0; i <= last; i++) {
        u32 nid = path_nodes[i];
        u32 caps = hda_get(nid, 0xF00, 0x09);
        hda_set(nid, 0x705, 0);
        if (i < last) {
            hda_set(nid, 0x701, path_idx[i]);     /* select connection */
            hda_amp_on(nid, caps, (int)path_idx[i]);
        } else hda_amp_on(nid, caps, -1);
        if (i == 0) { hda_set(nid, 0x707, 0x40); hda_set(nid, 0x70C, 0x02); }   /* out enable, EAPD */
    }
    hda_set(dac, 0x2, 0x0011);                    /* 48k, 16-bit, stereo */
    hda_set(dac, 0x706, 0x10);                    /* stream tag 1, channel 0 */
    return true;
}

static bool hda_init(pci_device_t *d, i16 *ring) {
    u32 bar = d->bar[0] & ~0xFu;
    if (!bar) return false;
    paging_map_mmio(bar, 0x4000);
    hda = (volatile u8 *)(uintptr_t)bar;
    u16 cmd = pci_read16(d->bus, d->device, d->function, 0x04);
    pci_write32(d->bus, d->device, d->function, 0x04, cmd | 0x06);

    /* controller reset */
    R32(0x08) &= ~1u;
    if (!wait_for((volatile u32 *)(hda + 0x08), 1, 0, 100)) return false;
    timer_wait(2);
    R32(0x08) |= 1u;
    if (!wait_for((volatile u32 *)(hda + 0x08), 1, 1, 100)) return false;
    timer_wait(10);
    u16 codecs = R16(0x0E) & 0x7FFF;
    alog("[audio] hda statests=0x", codecs);
    if (!codecs) return false;
    u16 gcap = R16(0x00);
    u32 iss = (gcap >> 8) & 0xF, oss = (gcap >> 12) & 0xF;
    if (!oss) return false;
    hda_sd = 0x80 + iss * 0x20;

    /* CORB / RIRB */
    R8(0x4C) = 0; R8(0x5C) = 0;
    timer_wait(2);
    R8(0x4E) = 2; R8(0x5E) = 2;                   /* 256 entries */
    R32(0x40) = (u32)(uintptr_t)corb; R32(0x44) = 0;
    R32(0x50) = (u32)(uintptr_t)rirb; R32(0x54) = 0;
    R16(0x4A) = 0x8000;
    for (u32 t = timer_ms(); !(R16(0x4A) & 0x8000) && timer_ms() - t < 20; ) {}
    R16(0x4A) = 0;
    for (u32 t = timer_ms(); (R16(0x4A) & 0x8000) && timer_ms() - t < 20; ) {}
    corb_wp = 0; R16(0x48) = 0;
    R16(0x58) = 0x8000; rirb_rp = 0;
    R16(0x5A) = 1;
    R8(0x4C) = 2; R8(0x5C) = 2;                   /* DMA run */
    timer_wait(2);

    bool ok = false;
    for (u32 c = 0; c < 15 && !ok; c++)
        if (codecs & (1u << c)) ok = hda_setup_codec(c);
    if (!ok) return false;

    /* output stream: reset, BDL, format */
    u32 sd = hda_sd;
    R8(sd) = 1;
    for (u32 t = timer_ms(); !(R8(sd) & 1) && timer_ms() - t < 20; ) {}
    R8(sd) = 0;
    for (u32 t = timer_ms(); (R8(sd) & 1) && timer_ms() - t < 20; ) {}
    u32 bytes = AUDIO_RING_FRAMES * 4;
    for (int i = 0; i < 4; i++) {
        hda_bdl[i].addr = (u64)(uintptr_t)ring + (u64)i * (bytes / 4);
        hda_bdl[i].len  = bytes / 4;
        hda_bdl[i].ioc  = 0;
    }
    R32(sd + 0x18) = (u32)(uintptr_t)hda_bdl; R32(sd + 0x1C) = 0;
    R32(sd + 0x08) = bytes;
    R16(sd + 0x0C) = 3;
    R16(sd + 0x12) = 0x0011;
    R8(sd + 2) = 0x10;                            /* tag 1 */
    R8(sd) = 0x02;                                /* RUN */
    timer_wait(2);
    alog("[audio] hda LPIB after start=0x", R32(sd + 0x04));
    return true;
}
static u32 hda_pos(void) { return R32(hda_sd + 0x04) / 4; }

/* ───────────────────────────── ICH AC97 ──────────────────────────────────── */
static u16 nam, nabm;
static struct { u32 addr; u32 len_ctl; } ac_bdl[32] __attribute__((aligned(8)));
#define NABM_PO 0x10

static bool ac97_init(pci_device_t *d, i16 *ring) {
    if (!(d->bar[0] & 1) || !(d->bar[1] & 1)) return false;
    nam = (u16)(d->bar[0] & 0xFFFC); nabm = (u16)(d->bar[1] & 0xFFFC);
    u16 cmd = pci_read16(d->bus, d->device, d->function, 0x04);
    pci_write32(d->bus, d->device, d->function, 0x04, cmd | 0x05);
    outl(nabm + 0x2C, 0x02);                      /* cold reset release */
    u32 t = timer_ms();
    while (!(inl(nabm + 0x30) & 0x100) && timer_ms() - t < 500) {}
    if (!(inl(nabm + 0x30) & 0x100)) serial_write("[audio] ac97: codec ready timeout (continuing)\n");
    outw(nam + 0x00, 0);                          /* codec reset */
    timer_wait(10);
    outw(nam + 0x02, 0x0000);                     /* master 0 dB, unmuted */
    outw(nam + 0x18, 0x0808);                     /* PCM out: 0 dB */
    outw(nam + 0x2A, (u16)(inw(nam + 0x2A) & ~1u));  /* VRA off: fixed 48 kHz */
    outb(nabm + NABM_PO + 0x0B, 0x02);            /* reset PO box */
    for (t = timer_ms(); (inb(nabm + NABM_PO + 0x0B) & 2) && timer_ms() - t < 20; ) {}
    u32 per = AUDIO_RING_FRAMES * 4 / 32;         /* bytes per entry */
    for (int i = 0; i < 32; i++) {
        ac_bdl[i].addr = (u32)(uintptr_t)ring + (u32)i * per;
        ac_bdl[i].len_ctl = per / 2;              /* samples */
    }
    outl(nabm + NABM_PO + 0x00, (u32)(uintptr_t)ac_bdl);
    outb(nabm + NABM_PO + 0x05, 31);              /* LVI */
    outb(nabm + NABM_PO + 0x0B, 0x01);            /* run */
    return true;
}
static bool ac_held;
static u32 ac97_pos(void) {
    u32 per_frames = AUDIO_RING_FRAMES / 32;
    u32 civ, picb;
    for (u32 i = 0;; i++) {                       /* both from the same moment: the card may go on to the next piece in between */
        civ = inb(nabm + NABM_PO + 0x04) & 31;
        picb = inw(nabm + NABM_PO + 0x08);
        if ((inb(nabm + NABM_PO + 0x04) & 31) == civ || i == 3) break;
    }
    if (picb > per_frames * 2) picb = per_frames * 2;
    u32 pos = civ * per_frames + (per_frames * 2 - picb) / 2;
    /* keep LVI trailing the cursor; write it only when CIV moves (every
     * ~10.7 ms), since each port write is a costly VM exit under a hypervisor */
    static u32 last_civ = 0xFF;
    if (ac_held) last_civ = 0xFF;                 /* audio_hw_hold has it */
    else if (civ != last_civ) { last_civ = civ; outb(nabm + NABM_PO + 0x05, (u8)((civ + 31) & 31)); }
    return pos % AUDIO_RING_FRAMES;
}

/* ───────────────────────────── dispatch ──────────────────────────────────── */
bool audio_hw_init(i16 *ring) {
    pci_device_t *d = pci_find_class(0x04, 0x03);
    if (d && hda_init(d, ring)) { pci_claim(d, "HD Audio"); g_kind = AUDIO_BACKEND_HDA; return true; }
    d = pci_find_class(0x04, 0x01);
    if (d && d->vendor_id == 0x8086 && ac97_init(d, ring)) { pci_claim(d, "AC97 audio"); g_kind = AUDIO_BACKEND_AC97; return true; }
    return false;
}
u32 audio_hw_position(void) {
    if (g_kind == AUDIO_BACKEND_HDA) return hda_pos() % AUDIO_RING_FRAMES;
    if (g_kind == AUDIO_BACKEND_AC97) return ac97_pos();
    return 0;
}

void audio_hw_hold(bool on) {
    if (g_kind != AUDIO_BACKEND_AC97 || (!on && !ac_held)) return;
    u32 civ = inb(nabm + NABM_PO + 0x04) & 31;
    static u32 at; if (on && ac_held && at == civ) return;
    ac_held = on; at = civ;
    outb(nabm + NABM_PO + 0x05, (u8)(on ? civ : (civ + 31) & 31));     /* the last piece it may play */
}

/* Stop the output DMA engine so it no longer reads guest memory (power off /
 * reboot). Safe to call when no backend is present. */
void audio_hw_quiesce(void) {
    if (g_kind == AUDIO_BACKEND_HDA) { R8(hda_sd) = 0; R8(0x4C) = 0; R8(0x5C) = 0; }
    else if (g_kind == AUDIO_BACKEND_AC97) outb(nabm + NABM_PO + 0x0B, 0x00);
}
