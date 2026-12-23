/* =============================================================================
 * CareOS v9 -- kernel/kernel.c
 * Licensed under the GNU General Public License v3 (GPLv3).
 * Copyright (C) 2026 [Your Name]
 * ============================================================================= */
#include "fpu.h"
#include "kernel.h"
#include "version.h"
#include "ext2.h"
#include "recovery.h"
#include "smp.h"
#include "acpi.h"
#include "usb.h"
#include "appdb.h"
#include "native.h"
#include "klog.h"
#include "gui.h"
#include "audio_mixer.h"
#include "mixer.h"

#define MB2_MAGIC 0x36D76289u

#define MB2_TAG_END         0u
#define MB2_TAG_FRAMEBUFFER 8u

typedef struct {
    u32 type;
    u32 size;
} __attribute__((packed)) mb2_tag_t;

typedef struct {
    u32 type;
    u32 size;
    u64 fb_addr;
    u32 fb_pitch;
    u32 fb_width;
    u32 fb_height;
    u8  fb_bpp;
    u8  fb_type;
    u16 reserved;
    u8  red_field_pos;
    u8  red_mask_size;
    u8  green_field_pos;
    u8  green_mask_size;
    u8  blue_field_pos;
    u8  blue_mask_size;
} __attribute__((packed)) mb2_tag_fb_t;

static void slog_u32(const char *label, u32 v){
    serial_write(label);
    char b[12];
    kutoa(v, b, 16);
    serial_write("0x");
    serial_write(b);
    serial_write("\n");
}

static void slog_stage(int n, const char *desc){
    serial_write("\n[STAGE ");
    char b[4];
    kutoa((u32)n, b, 10);
    serial_write(b);
    serial_write("] ");
    serial_write(desc);
    serial_write("\n");
}

static void slog_ok(const char *subsys){
    serial_write("  [OK] ");
    serial_write(subsys);
    serial_write("\n");
}

/* Bridge the GUI mixer core (gui/mixer.c, Sound popover) to the audio driver's
 * master volume/mute. Per-app stream gains stay in the kernel mixer. */
static void mixer_be_apply_master(int pct, bool muted) {
    audio_master_set((u8)(pct < 0 ? 0 : pct > 100 ? 100 : pct));
    audio_master_set_muted(muted);
}
static int mixer_be_read_master(void) { return (int)audio_master_get(); }
static const mixer_backend_t g_audio_mixer_backend = {
    "HW audio", mixer_be_apply_master, mixer_be_read_master, NULL
};

static void enable_sse(void) {
    u64 cr0, cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1u << 2); /* clear EM */
    cr0 |= (1u << 1);  /* set MP */
    cr0 |= (1u << 16); /* set WP: ring-0 writes respect read-only and copy-on-write user pages */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1u << 9);  /* set OSFXSR */
    cr4 |= (1u << 10); /* set OSXMMEXCPT */
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4));
    fpu_init();
}

static void slog_hex64(const char *label, u64 v) {
    serial_write(label);
    serial_write("0x");
    char b[12];
    kutoa((u32)(v >> 32), b, 16); serial_write(b);
    kutoa((u32)(v & 0xFFFFFFFFu), b, 16); serial_write(b);
    serial_write("\n");
}

/* Copies an objcopy-embedded ELF blob into /bin/<bin_name> and launches it
 * as a ring-3 task. Returns the task id on success, -1 on failure. */
static int smoke_embed_and_launch(const char *bin_name, const u8 *start,
                                   const u8 *end, const char *task_name) {
    u32 elf_size = (u32)(uintptr_t)(end - start);
    serial_write("[smoke] "); serial_write(bin_name); serial_write(" ELF size = ");
    char sb[12]; kutoa(elf_size, sb, 10); serial_write(sb); serial_write("\n");

    if (elf_size == 0 || elf_size > FS_FILE_MAX_BYTES) {
        serial_write("[smoke] ERROR: bad ELF size for "); serial_write(bin_name); serial_write("\n");
        return -1;
    }

    fs_node_t *bin_dir = vfs_mkdir(vfs_root(), "bin");
    if (!bin_dir) bin_dir = vfs_find(vfs_root(), "bin");
    if (!bin_dir) return -1;

    fs_node_t *n = vfs_mkfile(bin_dir, bin_name);
    if (!n) return -1;

    if (vfs_file_reserve(n, elf_size) != 0) {
        serial_write("[smoke] ERROR: no heap for "); serial_write(bin_name); serial_write("\n");
        return -1;
    }
    kmemcpy(n->data, start, elf_size);
    n->size = elf_size;

    int tid = elf_load_user(n, task_name, -1);
    serial_write("[smoke] elf_load_user("); serial_write(bin_name); serial_write(") returned ");
    kitoa(tid, sb, 10); serial_write(sb); serial_write("\n");
    return tid;
}

void kernel_main(u64 magic, u64 mbi_addr){
    /* Stage 1: core hardware */
    slog_stage(1, "Hardware init");
    pmm_init();      slog_ok("PMM");
    gdt_init();      slog_ok("GDT");
    enable_sse();    slog_ok("SSE");
    serial_write("[boot] calling terminal_init...\n");
    terminal_init(); slog_ok("VGA terminal");
    serial_write("[boot] calling serial_init...\n");
    serial_init();   slog_ok("Serial (COM1)");
    serial_write("[boot] " CAREOS_NAME " (" CAREOS_VERSION ", " CAREOS_CODENAME ") " CAREOS_ARCH "\n");
    serial_write("[boot] calling idt_init...\n");
    idt_init();      slog_ok("IDT");

    if (magic != MB2_MAGIC) {
        serial_write("[FATAL] Bad Multiboot2 magic: 0x");
        char mb[16]; kutoa((u32)magic, mb, 16); serial_write(mb);
        serial_write("\n");
        terminal_write_colored("FATAL: Bad MB2 magic. Boot with Multiboot2 loader.\n",
            VGA_ENTRY_COLOR(VGA_RED, VGA_BLACK));
        __asm__ volatile("cli");
        while (1) __asm__ volatile("hlt");
    }

    /* Stage 2: core kernel services */
    slog_stage(2, "Core services");
    timer_init(PIT_HZ);  slog_ok("PIT timer");
    keyboard_init();     slog_ok("PS/2 keyboard");
    vfs_init();          slog_ok("VFS");
    native_boot_import(mbi_addr);

    /* Ensure standard VFS directories exist */
    {
        fs_node_t *usr = vfs_find(vfs_root(), "usr");
        if (!usr) usr = vfs_mkdir(vfs_root(), "usr");
        if (usr) { fs_node_t *b = vfs_find(usr, "bin"); if (!b) vfs_mkdir(usr, "bin"); }
        fs_node_t *var = vfs_find(vfs_root(), "var");
        if (!var) var = vfs_mkdir(vfs_root(), "var");
        if (var) { fs_node_t *pkg = vfs_find(var, "pkg"); if (!pkg) vfs_mkdir(var, "pkg"); }

        /* /System directory with info and Care language samples */
        fs_node_t *sys = vfs_find(vfs_root(), "System");
        if (!sys) sys = vfs_mkdir(vfs_root(), "System");
        if (sys) {
            fs_node_t *ver = vfs_mkfile(sys, "version");
            if (ver) {
                const char *s = CAREOS_NAME "\nVersion: " CAREOS_VERSION "\nCodename: " CAREOS_CODENAME "\nArch: " CAREOS_ARCH "\n";
                vfs_write(ver, s, (u32)kstrlen(s));
            }
            fs_node_t *inf = vfs_mkfile(sys, "info");
            if (inf) {
                const char *s =
                    "CareOS is a lightweight custom operating system.\n"
                    "Built from scratch in C and x86-64 assembly.\n"
                    "Features: GUI, networking, VFS, package manager.\n"
                    "Care Language (.cl) is the native scripting language.\n";
                vfs_write(inf, s, (u32)kstrlen(s));
            }
            fs_node_t *samp = vfs_mkdir(sys, "samples");
            if (samp) {
                fs_node_t *h = vfs_mkfile(samp, "hello.cl");
                if (h) {
                    const char *s =
                        "# Hello World in Care language\n"
                        "var name = \"CareOS\";\n"
                        "print \"Hello from \" + name + \"!\";\n"
                        "var x = 42;\n"
                        "print \"The answer is \" + x;\n";
                    vfs_write(h, s, (u32)kstrlen(s));
                }
                fs_node_t *ct = vfs_mkfile(samp, "counter.cl");
                if (ct) {
                    const char *s =
                        "# Counter example\n"
                        "var i = 1;\n"
                        "while (i <= 5) {\n"
                        "    print i;\n"
                        "    i = i + 1;\n"
                        "}\n"
                        "print \"Done!\";\n";
                    vfs_write(ct, s, (u32)kstrlen(s));
                }
                fs_node_t *fb = vfs_mkfile(samp, "grades.cl");
                if (fb) {
                    const char *s =
                        "# Grade checker and sum calculator\n"
                        "var score = 85;\n"
                        "print \"Score: \" + score;\n"
                        "if (score >= 90) {\n"
                        "    print \"Grade: A\";\n"
                        "} else {\n"
                        "    if (score >= 80) {\n"
                        "        print \"Grade: B\";\n"
                        "    } else {\n"
                        "        if (score >= 70) {\n"
                        "            print \"Grade: C\";\n"
                        "        } else {\n"
                        "            print \"Grade: F\";\n"
                        "        }\n"
                        "    }\n"
                        "}\n"
                        "var i = 1;\n"
                        "var sum = 0;\n"
                        "while (i <= 10) {\n"
                        "    sum = sum + i;\n"
                        "    i = i + 1;\n"
                        "}\n"
                        "print \"Sum 1..10 = \" + sum;\n";
                    vfs_write(fb, s, (u32)kstrlen(s));
                }
            }
        }
    }
    paging_init();       slog_ok("Paging");
    pmm_apply_map(mbi_addr);
    syscall_init();      slog_ok("Syscalls");
    { extern void lx_init(void); lx_init(); slog_ok("Linux personality"); }

    /* Stage 3: devices, persistence, userland services */
    slog_stage(3, "Device and persistence init");
    rtc_init();          slog_ok("RTC");
    pci_init();          slog_ok("PCI");
    audio_init();        slog_ok("Audio");
    if (audio_available()) mixer_register_backend(&g_audio_mixer_backend);
    /* Block-device registry (AHCI / virtio-blk / NVMe) is probed from inside
     * ata_init(), so every disk is registered before ext2 mounts. */
    ata_init();          slog_ok("ATA/IDE");
    { extern void lxdisk_init(void); lxdisk_init(); }
    acpi_init();         slog_ok("ACPI");
    usb_init();          slog_ok("USB (xHCI)");
#ifdef CAREOS_USB_TEST
    if (usbstor_present()) {
        static u8 tb[1024];
        int r0 = usbstor_read(0, 1, tb);
        serial_write(r0 == 0 && tb[510] == 0x55 && tb[511] == 0xAA ? "[usbtest] storage read sector0 sig OK\n" : "[usbtest] storage read FAILED\n");
        for (int i = 0; i < 1024; i++) tb[i] = (u8)(i * 7 + 3);
        int w = usbstor_write(8, 2, tb);
        static u8 rb[1024]; kmemset(rb, 0, sizeof rb);
        int r1 = usbstor_read(8, 2, rb);
        bool same = (w == 0 && r1 == 0);
        for (int i = 0; i < 1024 && same; i++) if (rb[i] != tb[i]) same = false;
        serial_write(same ? "[usbtest] storage write/readback OK\n" : "[usbtest] storage write/readback FAILED\n");
    }
#if CAREOS_USB_TEST == 2
    power_shutdown();
#elif CAREOS_USB_TEST == 3
    power_reboot();
#endif
#endif
    if (ext2_mount() == 0) {
        slog_ok("ext2");
        ext2_journal_init();
        recovery_boot_early(mbi_addr);   /* journal replay / fsck / recovery menu */
    } else {
        serial_write("[kernel] WARNING: ext2 mount failed - run make format-disk\n");
    }

    /* TEMP: ext2 read test -- remove after verification */
    {
        u32 root_ino = ext2_path_to_inode("/");
        serial_write(root_ino == 2 ? "[ext2 test] root OK\n" : "[ext2 test] root FAILED\n");
    }

    settings_init();     slog_ok("Settings");
    { extern void trustlog_boot(void); trustlog_boot(); }   /* update history, last panic note */
    recovery_boot_late();                /* before /home is mounted */
    vfs_storage_online();slog_ok("Home persistence");
    klog_boot_online();  slog_ok("Persistent log (/var/log)");

    /* Inject embedded DOOM1.WAD into /home/user after storage is online.
     * Temporarily clear the directory's ext2 inode so vfs_mkfile creates
     * a pure in-memory node instead of trying to write 4MB to ext2. */
    {
        extern u8 _binary_DOOM1_WAD_start[];
        extern u8 _binary_DOOM1_WAD_end[];
        u32 wad_size = (u32)(uintptr_t)(_binary_DOOM1_WAD_end - _binary_DOOM1_WAD_start);
        char _wsb[12];
        serial_write("[doom] WAD size = ");
        kutoa(wad_size, _wsb, 10); serial_write(_wsb); serial_write("\n");

        if (wad_size > 4) {
            const char *magic = (const char *)_binary_DOOM1_WAD_start;
            if ((magic[0]=='I'||magic[0]=='P') && magic[1]=='W' &&
                 magic[2]=='A' && magic[3]=='D') {
                fs_node_t *user_dir = vfs_resolve_path("/home/user");
                if (!user_dir) {
                    fs_node_t *home = vfs_find(vfs_root(), "home");
                    if (!home) home = vfs_mkdir(vfs_root(), "home");
                    if (home) {
                        /* Keep the directory disk-backed. Only the large WAD
                         * file below is an in-memory overlay; clearing home's
                         * inode here made every new /home/user file volatile. */
                        user_dir = vfs_mkdir(home, "user");
                    }
                }
                if (user_dir) {
                    u32 saved = user_dir->inode_num;
                    user_dir->inode_num = 0;
                    fs_node_t *wad_node = vfs_mkfile(user_dir, "DOOM1.WAD");
                    user_dir->inode_num = saved;
                    if (wad_node) {
                        /* Borrowed: the WAD lives in .data, so it must never
                         * be kfree'd. data_owned = false enforces that. */
                        wad_node->data       = (char *)_binary_DOOM1_WAD_start;
                        wad_node->capacity   = 0;
                        wad_node->data_owned = false;
                        wad_node->size       = wad_size;
                        wad_node->inode_num  = 0;
                        serial_write("[doom] DOOM1.WAD ready at /home/user/DOOM1.WAD\n");
                    } else {
                        serial_write("[doom] ERROR: vfs_mkfile failed for DOOM1.WAD\n");
                    }
                } else {
                    serial_write("[doom] ERROR: /home/user not found\n");
                }
            } else {
                serial_write("[doom] ERROR: DOOM1.WAD bad magic - replace with real WAD\n");
            }
        } else {
            serial_write("[doom] ERROR: DOOM1.WAD missing or empty\n");
        }
    }

    { extern void fs_selftest(void); fs_selftest(); }
    users_init();        slog_ok("Users");
    users_selftest();

    /* Must precede carepkg_init(): package installs register into the app
     * registry, and carepkg_init() replays its persisted package list. */
    appdb_init();        slog_ok("App registry");

    carepkg_init();      slog_ok("CarePackage manager");
    store_seed();
    serial_write("[boot] Initializing scheduler...\n");
    scheduler_init();    slog_ok("Scheduler");
    native_selftest();
    extern void web_selftest(u64 mbi);
    web_selftest(mbi_addr);
    care_lang_selftest();

#if !defined(CAREOS_SKIP_SMOKE_TESTS)
    /* ── Ring-3 smoke tests: must run after scheduler_init(), which resets
     * the task table — anything launched before it never actually runs. ── */
    {
        extern u8 _binary_tests_ring3_exit_start[];
        extern u8 _binary_tests_ring3_exit_end[];
        smoke_embed_and_launch("ring3_exit", _binary_tests_ring3_exit_start,
                                _binary_tests_ring3_exit_end, "ring3_exit");
    }

    /* ── Address-space isolation test: launch two processes that each write
     * a distinct marker to the same virtual address, then verify each kept
     * its own physical frame. See docs/superpowers/specs/
     * 2026-07-20-per-process-address-spaces-design.md ── */
    {
        extern u8 _binary_tests_ring3_isolate_a_start[];
        extern u8 _binary_tests_ring3_isolate_a_end[];
        extern u8 _binary_tests_ring3_isolate_b_start[];
        extern u8 _binary_tests_ring3_isolate_b_end[];

        int tid_a = smoke_embed_and_launch("ring3_isolate_a",
                        _binary_tests_ring3_isolate_a_start,
                        _binary_tests_ring3_isolate_a_end, "isolate_a");
        int tid_b = smoke_embed_and_launch("ring3_isolate_b",
                        _binary_tests_ring3_isolate_b_start,
                        _binary_tests_ring3_isolate_b_end, "isolate_b");

        if (tid_a < 0 || tid_b < 0) {
            serial_write("[isolation-test] FAIL: could not launch test tasks\n");
        } else {
            /* isolate_a/b never exit (they spin after writing their marker,
             * specifically so their address space stays alive to inspect --
             * see tests/ring3_isolate_a.asm) -- just give them a generous,
             * fixed number of scheduler rotations to run, then inspect. */
            for (int i = 0; i < 64; i++) {
                task_yield();
            }

            u64 dir_a = task_get_cr3(tid_a);
            u64 dir_b = task_get_cr3(tid_b);
            u64 phys_a = paging_translate((pde_t *)dir_a, 0x8040001000ULL);
            u64 phys_b = paging_translate((pde_t *)dir_b, 0x8040001000ULL);
            u32 val_a = (phys_a != ~0ULL) ? *(volatile u32 *)phys_a : 0;
            u32 val_b = (phys_b != ~0ULL) ? *(volatile u32 *)phys_b : 0;

            slog_hex64("[isolation-test] phys_a = ", phys_a);
            slog_hex64("[isolation-test] phys_b = ", phys_b);
            slog_hex64("[isolation-test] val_a  = ", (u64)val_a);
            slog_hex64("[isolation-test] val_b  = ", (u64)val_b);

            bool pass = (phys_a != ~0ULL) && (phys_b != ~0ULL) &&
                        (phys_a != phys_b) &&
                        (val_a == 0xAAAAAAAAu) && (val_b == 0xBBBBBBBBu);
            serial_write(pass ? "[isolation-test] PASS\n" : "[isolation-test] FAIL\n");

            /* isolate_a/b spin forever by design (see ring3_isolate_a.asm) --
             * now that inspection is done, reap them explicitly: mark dead
             * first so the scheduler never picks them again, then free
             * their private address spaces so they don't leak for the rest
             * of boot. */
            task_kill(tid_a);
            task_kill(tid_b);
            paging_switch_kernel();
            paging_free_dir((pde_t *)dir_a);
            paging_free_dir((pde_t *)dir_b);
        }
    }
#endif /* CAREOS_SKIP_SMOKE_TESTS */

    e1000_init();
    net_init();          slog_ok("Networking");
    smp_init();          /* the other processors; no-op unless built with SMP=1 */
    { extern void sched_go_apart(void); sched_go_apart(); }      /* programs run there from now on */
    { extern void linux_selftest(void); linux_selftest(); }      /* its tests use the network */
#ifdef CAREOS_BLK_SELFTEST
    { extern void net_selftest(void); net_selftest(); }
    smp_selftest();
#endif

    /* Stage 4: framebuffer detection */
    slog_stage(4, "Framebuffer detection");

    u32 fb_w = 0, fb_h = 0, fb_pitch = 0, fb_bpp = 0;
    u64 fb_addr = 0;
    u8 fb_r_pos = 16, fb_g_pos = 8, fb_b_pos = 0;

    slog_u32("  MB2 magic  = ", (u32)magic);
    slog_u32("  MB2 mbi    = ", (u32)mbi_addr);

    bool want_gpu = true;                      /* boot parameter "nogpu" is the kill switch */
    if (mbi_addr) {
        u32 *hdr = (u32*)(uintptr_t)mbi_addr;
        u32 total = hdr[0];
        slog_u32("  MB2 total  = ", total);

        u32 offset = 8;
        while (offset < total) {
            mb2_tag_t *tag = (mb2_tag_t*)(mbi_addr + offset);
            if (tag->type == MB2_TAG_END) break;
            if (tag->type == 1) {                      /* MB2 command line */
                const char *cl = (const char *)tag + 8;
                for (u32 k = 0; cl[k]; k++)
                    if (cl[k] == 'n' && cl[k+1] == 'o' && cl[k+2] == 'g' && cl[k+3] == 'p' && cl[k+4] == 'u') want_gpu = false;
                    else if (cl[k] == 'n' && cl[k+1] == 'o' && cl[k+2] == 'g' && cl[k+3] == 'm' && cl[k+4] == 'r') gfx_gmr_present = false;
                    else if (cl[k] == 'n' && cl[k+1] == 'o' && cl[k+2] == 'v' && cl[k+3] == 'g' && cl[k+4] == 'p' && cl[k+5] == 'u') gfx_vgpu_present = false;
            }

            if (tag->type == MB2_TAG_FRAMEBUFFER) {
                mb2_tag_fb_t *fb = (mb2_tag_fb_t*)tag;
                fb_addr  = fb->fb_addr;
                fb_pitch = fb->fb_pitch;
                fb_w     = fb->fb_width;
                fb_h     = fb->fb_height;
                fb_bpp   = fb->fb_bpp;

                if (fb->fb_type == 1) {
                    fb_r_pos = fb->red_field_pos;
                    fb_g_pos = fb->green_field_pos;
                    fb_b_pos = fb->blue_field_pos;
                    serial_write("  [FB] Direct-color mask shifts parsed\n");
                }

                slog_u32("  FB addr    = ", (u32)fb_addr);
                slog_u32("  FB width   = ", fb_w);
                slog_u32("  FB height  = ", fb_h);
                slog_u32("  FB pitch   = ", fb_pitch);
                slog_u32("  FB bpp     = ", fb_bpp);
                slog_ok("MB2 framebuffer tag found");
            }

            offset += (tag->size + 7u) & ~7u;
        }
    } else {
        serial_write("  [WARN] No MBI pointer, probing VBE\n");
    }

    /* Fallback probe for QEMU/Bochs VBE */
    if (!fb_addr || fb_w == 0 || (fb_bpp != 32 && fb_bpp != 24)) {
        serial_write("  [INFO] No valid MB2 FB, probing VBE ports\n");

        #define VBE_DISPI_IOPORT_INDEX  0x01CE
        #define VBE_DISPI_IOPORT_DATA   0x01CF
        #define VBE_DISPI_INDEX_XRES    0x01
        #define VBE_DISPI_INDEX_YRES    0x02
        #define VBE_DISPI_INDEX_BPP     0x03
        #define VBE_DISPI_INDEX_ENABLE  0x04
        #define VBE_DISPI_ENABLED       0x01
        #define VBE_DISPI_LFB_ENABLED   0x40

        typedef struct {
            u16 w, h;
        } vbe_mode_t;

        static const vbe_mode_t modes[] = {
            {1920, 1080},
            {1600,  900},
            {1280,  720},
            {1024,  768},
        };

        pci_device_t *disp = pci_find_class(0x03, 0x00);
        if (disp) {
            u32 bar0 = disp->bar[0] & ~0xFu;
            slog_u32("  VGA BAR0   = ", bar0);
            if (bar0 >= 0x100000u) {
                for (u32 i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
                    outw(VBE_DISPI_IOPORT_INDEX, 0x00);
                    outw(VBE_DISPI_IOPORT_DATA,  0xB0C4);
                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_XRES);
                    outw(VBE_DISPI_IOPORT_DATA,  modes[i].w);
                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_YRES);
                    outw(VBE_DISPI_IOPORT_DATA,  modes[i].h);
                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_BPP);
                    outw(VBE_DISPI_IOPORT_DATA,  32);
                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_ENABLE);
                    outw(VBE_DISPI_IOPORT_DATA,  VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_XRES);
                    u16 got_w = inw(VBE_DISPI_IOPORT_DATA);
                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_YRES);
                    u16 got_h = inw(VBE_DISPI_IOPORT_DATA);
                    outw(VBE_DISPI_IOPORT_INDEX, VBE_DISPI_INDEX_BPP);
                    u16 got_bpp = inw(VBE_DISPI_IOPORT_DATA);

                    if (got_w == modes[i].w && got_h == modes[i].h && got_bpp == 32) {
                        fb_addr  = (u64)(uintptr_t)bar0;
                        fb_w     = got_w;
                        fb_h     = got_h;
                        fb_bpp   = 32;
                        fb_pitch = (u32)got_w * 4u;
                        paging_map_framebuffer(bar0, (u32)got_h * fb_pitch);
                        serial_write("  [FB] VBE fallback selected\n");
                        slog_u32("  FB width   = ", fb_w);
                        slog_u32("  FB height  = ", fb_h);
                        break;
                    }
                }
            }
        }
    }

    /* Still nothing drawable (no VGA card: GRUB leaves a text-mode buffer at
     * 0xA0000): a VirtIO GPU can show a screen drawn in RAM. */
    bool fb_in_ram = false;
    if (want_gpu && gfx_vgpu_present &&
        (!fb_addr || fb_w == 0 || (fb_bpp != 32 && fb_bpp != 24) || fb_addr < 0x100000u)) {
        u32 vw = 0, vh = 0, *ram = vgpu_boot_display(&vw, &vh);
        if (ram) {
            fb_addr = (u64)(uintptr_t)ram; fb_w = vw; fb_h = vh; fb_bpp = 32; fb_pitch = vw * 4u;
            fb_r_pos = 16; fb_g_pos = 8; fb_b_pos = 0;
            fb_in_ram = true;
        }
    }

    if (!fb_addr || fb_w == 0) {
        serial_write("[FATAL] No framebuffer found\n");
        terminal_write_colored("FATAL: No framebuffer found. Check GRUB gfxpayload.\n",
            VGA_ENTRY_COLOR(VGA_RED, VGA_BLACK));
        __asm__ volatile("cli");
        while (1) __asm__ volatile("hlt");
    }
    { pci_device_t *dv = pci_find_class(0x03, 0x00); if (dv) pci_claim(dv, "Framebuffer"); }   /* Monitor > Devices; vmsvga renames it */

    if ((u32)fb_addr >= 0x100000u && !fb_in_ram)
        paging_map_framebuffer((u32)fb_addr, fb_h * fb_pitch);

    slog_u32("  FB ready: bpp=", fb_bpp);

    if (!want_gpu) serial_write("[gpu] disabled by nogpu boot parameter\n");
    else if (gpu_init((u32)fb_addr, fb_w, fb_h, fb_pitch)) slog_ok("GPU");
    else if (gfx_vgpu_present && vgpu_init((u32)fb_addr)) slog_ok("VirtIO GPU");

    /* Stage 5: GUI */
    slog_stage(5, "GUI launch");
    gfx_set_pixel_format(fb_r_pos, fb_g_pos, fb_b_pos);
    serial_write("  Calling gui_init...\n");
    gui_init((u32*)fb_addr, fb_w, fb_h, fb_pitch);
    serial_write("  gui_init complete\n");
    vesa_init();          slog_ok("VESA/BGA");

    klog_boot_done();
#ifdef CAREOS_QA_CRASH
    /* QA only: exercise the crash-report paths with a synthetic ring-3 fault
     * (queued from "interrupt" context, drained by klog_poll) and a direct
     * synchronous report. Build with BUILD_DEFS=-DCAREOS_QA_CRASH ... */
    {
        registers_t fr; kmemset(&fr, 0, sizeof fr);
        fr.int_no = 14; fr.err_code = 6; fr.rip = 0x8000001234ULL; fr.cs = 0x23;
        fr.rsp = 0x8040001000ULL; fr.rbp = 0; fr.rax = 0xdeadbeef;
        klog_user_crash(&fr);
        char p[110];
        log_crash_report("qa-direct", "synthetic report", &fr, p, sizeof p);
        serial_write("[qa] direct report: "); serial_write(p); serial_write("\n");
    }
#endif
    serial_write("  Calling gui_run (enters main loop)...\n");
    gui_run();

    serial_write("[WARN] gui_run returned, falling back to shell\n");
    terminal_init();
    shell_run();
    __asm__ volatile("cli");
    while (1) __asm__ volatile("hlt");
}
