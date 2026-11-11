/* =============================================================================
 * CareOS - kernel/acpi.c
 * Minimal ACPI: RSDP -> RSDT/XSDT -> FADT, _S5_ sleep type from the DSDT AML,
 * SCI enable handshake, S5 soft-off through PM1a/PM1b_CNT, and the FADT
 * RESET_REG. Physical memory below 4 GiB is identity mapped, so tables are
 * dereferenced directly (tables above 4 GiB are ignored).
 * ============================================================================= */
#include "acpi.h"

typedef struct { char sig[4]; u32 len; u8 rev; u8 csum; char oem[6]; char oemtab[8]; u32 oemrev; u32 cid; u32 crev; } __attribute__((packed)) sdt_hdr_t;
typedef struct { char sig[8]; u8 csum; char oem[6]; u8 rev; u32 rsdt; u32 len; u64 xsdt; u8 xcsum; u8 res[3]; } __attribute__((packed)) rsdp_t;

static bool g_have_fadt, g_have_s5, g_enabled;
static u32  g_smi_cmd, g_pm1a_cnt, g_pm1b_cnt;
static u8   g_acpi_enable;
static u16  g_slp_typa, g_slp_typb;
static bool g_reset_ok;
static u8   g_reset_space, g_reset_val;
static u64  g_reset_addr;

static bool csum_ok(const void *p, u32 len) {
    u8 s = 0; const u8 *b = (const u8 *)p;
    for (u32 i = 0; i < len; i++) s = (u8)(s + b[i]);
    return s == 0;
}
static bool sig_eq(const char *a, const char *b, int n) {
    for (int i = 0; i < n; i++) if (a[i] != b[i]) return false;
    return true;
}

static const rsdp_t *find_rsdp(void) {
    u32 ebda = (u32)(*(volatile u16 *)0x40E) << 4;
    struct { u32 start, end; } rg[2] = { { ebda, ebda + 1024 }, { 0xE0000, 0x100000 } };
    for (int r = 0; r < 2; r++) {
        if (r == 0 && (ebda < 0x80000 || ebda >= 0xA0000)) continue;
        for (u32 a = rg[r].start & ~15u; a + 20 <= rg[r].end; a += 16) {
            const rsdp_t *p = (const rsdp_t *)(uintptr_t)a;
            if (sig_eq(p->sig, "RSD PTR ", 8) && csum_ok(p, 20)) return p;
        }
    }
    return NULL;
}

/* Search the DSDT AML for  Name(_S5_, Package(){ typa, typb, ...}) */
static void parse_s5(const u8 *dsdt, u32 len) {
    if (len < 44) return;
    for (u32 i = 36; i + 8 < len; i++) {
        if (dsdt[i] != '_' || dsdt[i+1] != 'S' || dsdt[i+2] != '5' || dsdt[i+3] != '_') continue;
        /* Preceded by NameOp (0x08) optionally with a '\' root prefix. */
        if (!(dsdt[i-1] == 0x08 || (i >= 2 && dsdt[i-2] == 0x08 && dsdt[i-1] == '\\'))) continue;
        if (dsdt[i+4] != 0x12) continue;                    /* PackageOp */
        u32 p = i + 5;
        p += ((dsdt[p] >> 6) & 3) + 1;                      /* PkgLength bytes */
        p++;                                                /* NumElements    */
        if (p + 3 >= len) return;
        if (dsdt[p] == 0x0A) p++;                           /* BytePrefix     */
        g_slp_typa = dsdt[p++];
        if (dsdt[p] == 0x0A) p++;
        g_slp_typb = dsdt[p];
        g_have_s5 = true;
        return;
    }
}

static void parse_fadt(const u8 *f) {
    const sdt_hdr_t *h = (const sdt_hdr_t *)f;
    if (h->len < 80) return;
    g_smi_cmd     = *(const u32 *)(f + 48);
    g_acpi_enable = f[52];
    g_pm1a_cnt    = *(const u32 *)(f + 64);
    g_pm1b_cnt    = *(const u32 *)(f + 68);
    u64 dsdt = *(const u32 *)(f + 40);
    if (h->len >= 148 && h->rev >= 2) {
        u64 x = *(const u64 *)(f + 140);
        if (x) dsdt = x;
    }
    if (h->len >= 129 && h->rev >= 2) {
        u32 flags = *(const u32 *)(f + 112);
        if (flags & (1u << 10)) {                           /* RESET_REG_SUP */
            g_reset_space = f[116];
            g_reset_addr  = *(const u64 *)(f + 120);
            g_reset_val   = f[128];
            g_reset_ok    = (g_reset_space == 0 || g_reset_space == 1) && g_reset_addr && g_reset_addr < 0x100000000ULL;
            if (g_reset_space == 1 && g_reset_addr > 0xFFFF) g_reset_ok = false;
        }
    }
    g_have_fadt = g_pm1a_cnt != 0;
    if (dsdt && dsdt < 0x100000000ULL) {
        const sdt_hdr_t *d = (const sdt_hdr_t *)(uintptr_t)dsdt;
        if (sig_eq(d->sig, "DSDT", 4) && d->len < (16u << 20)) parse_s5((const u8 *)d, d->len);
    }
}

void acpi_init(void) {
    const rsdp_t *r = find_rsdp();
    if (!r) { serial_write("[acpi] no RSDP found (power falls back to emulator ports)\n"); return; }
    serial_write("[acpi] RSDP found\n");
    const sdt_hdr_t *root = NULL; bool x64 = false;
    if (r->rev >= 2 && r->xsdt && r->xsdt < 0x100000000ULL) { root = (const sdt_hdr_t *)(uintptr_t)r->xsdt; x64 = true; }
    else if (r->rsdt) root = (const sdt_hdr_t *)(uintptr_t)r->rsdt;
    if (!root || root->len < 36 || root->len > (1u << 20)) return;
    u32 n = (root->len - 36) / (x64 ? 8 : 4);
    for (u32 i = 0; i < n; i++) {
        u64 a = x64 ? ((const u64 *)((const u8 *)root + 36))[i] : ((const u32 *)((const u8 *)root + 36))[i];
        if (!a || a >= 0x100000000ULL) continue;
        const sdt_hdr_t *t = (const sdt_hdr_t *)(uintptr_t)a;
        if (sig_eq(t->sig, "FACP", 4) && t->len >= 80 && t->len < 4096) { parse_fadt((const u8 *)t); break; }
    }
    char b[16];
    if (g_have_fadt) {
        serial_write("[acpi] FADT: PM1a_CNT=0x"); kutoa(g_pm1a_cnt, b, 16); serial_write(b);
        serial_write(g_have_s5 ? " S5 typ=0x" : " (no _S5_) typ=0x"); kutoa(g_slp_typa, b, 16); serial_write(b);
        serial_write(g_reset_ok ? " reset-reg=yes\n" : " reset-reg=no\n");
        /* Make sure ACPI mode is on (SCI_EN) before relying on PM1 control. */
        if (!(inw((u16)g_pm1a_cnt) & 1) && g_smi_cmd && g_acpi_enable) {
            outb((u16)g_smi_cmd, g_acpi_enable);
            for (u32 i = 0; i < 300000 && !(inw((u16)g_pm1a_cnt) & 1); i++) inb(0x80);
        }
        g_enabled = (inw((u16)g_pm1a_cnt) & 1) != 0;
    } else serial_write("[acpi] FADT not found\n");
}

bool acpi_available(void) { return g_have_fadt && g_have_s5; }

void acpi_shutdown(void) {
    if (acpi_available()) {
        serial_write("[acpi] S5 via PM1a_CNT\n");
        u16 v = (u16)((g_slp_typa << 10) | (1u << 13));
        outw((u16)g_pm1a_cnt, v);
        if (g_pm1b_cnt) outw((u16)g_pm1b_cnt, (u16)((g_slp_typb << 10) | (1u << 13)));
        for (u32 i = 0; i < 2000000; i++) inb(0x80);        /* give it time */
    }
}

void acpi_reboot(void) {
    if (g_reset_ok) {
        serial_write("[acpi] reset via FADT RESET_REG\n");
        if (g_reset_space == 1) outb((u16)g_reset_addr, g_reset_val);
        else *(volatile u8 *)(uintptr_t)g_reset_addr = g_reset_val;
        for (u32 i = 0; i < 2000000; i++) inb(0x80);
    }
}
