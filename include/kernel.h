#ifndef KERNEL_H
#define KERNEL_H

/* =============================================================================
 * CareOS Kernel - kernel.h
 * Core type definitions, macros, and function prototypes
 * ============================================================================= */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

/* -- Fundamental Types ---------------------------------------------------- */
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   i8;
typedef int16_t  i16;
typedef int32_t  i32;
typedef int64_t  i64;

/* -- Port I/O ------------------------------------------------------------- */
static inline void outb(u16 port, u8 val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline u8 inb(u16 port) {
    u8 ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static inline void outw(u16 port, u16 val) {
    __asm__ volatile ("outw %0, %1" : : "a"(val), "Nd"(port));
}
static inline u16 inw(u16 port) {
    u16 ret;
    __asm__ volatile ("inw %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static inline void outl(u16 port, u32 val) {
    __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port));
}
static inline u32 inl(u16 port) {
    u32 ret;
    __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static inline void io_wait(void) { outb(0x80, 0); }

/* -- VGA Text Mode -------------------------------------------------------- */
#define VGA_WIDTH   80
#define VGA_HEIGHT  25
#define VGA_MEMORY  ((volatile u16*)0xB8000)

/* VGA color codes */
typedef enum {
    VGA_BLACK=0, VGA_BLUE=1, VGA_GREEN=2, VGA_CYAN=3,
    VGA_RED=4, VGA_MAGENTA=5, VGA_BROWN=6, VGA_LIGHT_GREY=7,
    VGA_DARK_GREY=8, VGA_LIGHT_BLUE=9, VGA_LIGHT_GREEN=10,
    VGA_LIGHT_CYAN=11, VGA_LIGHT_RED=12, VGA_LIGHT_MAGENTA=13,
    VGA_YELLOW=14, VGA_WHITE=15
} vga_color;

#define VGA_ENTRY_COLOR(fg,bg)  ((u8)((bg)<<4|(fg)))
#define VGA_ENTRY(c,color)      ((u16)(c)|((u16)(color)<<8))

/* -- IDT / GDT ------------------------------------------------------------ */
#define GDT_CODE_SEG 0x08
#define GDT_DATA_SEG 0x10
#define IDT_ENTRIES  256

typedef struct {
    u16 limit_low;
    u16 base_low;
    u8  base_mid;
    u8  access;
    u8  granularity;
    u8  base_high;
} __attribute__((packed)) gdt_entry_t;

typedef struct {
    u16 limit;
    u64 base;
} __attribute__((packed)) gdt_ptr_t;

typedef struct {
    u16 base_low;
    u16 selector;
    u8  ist;        /* Interrupt Stack Table */
    u8  flags;
    u16 base_mid;
    u32 base_high;
    u32 reserved;
} __attribute__((packed)) idt_entry_t;

typedef struct {
    u16 limit;
    u64 base;
} __attribute__((packed)) idt_ptr_t;

/* CPU register snapshot (pushed by ISR stubs) */
typedef struct {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rbp, rdi, rsi, rdx, rcx, rbx, rax;
    u64 int_no, err_code;
    u64 rip, cs, rflags, rsp, ss;
} __attribute__((packed)) registers_t;

typedef void (*isr_handler_t)(registers_t*);

/* -- PIC ------------------------------------------------------------------ */
#define PIC1_CMD    0x20
#define PIC1_DATA   0x21
#define PIC2_CMD    0xA0
#define PIC2_DATA   0xA1
#define PIC_EOI     0x20
#define IRQ0        32

/* -- PIT Timer ------------------------------------------------------------ */
#define PIT_CHANNEL0    0x40
#define PIT_CMD         0x43
/* 250 Hz = 4 ms tick. Use timer_ms() for time. Not 1 kHz: under VirtualBox
 * on a Hyper-V host (NEM) a 1 kHz PIT made the VM's virtual clock run at
 * ~51% of real time (measured 2026-11-28), so the AC97 card fed the host only
 * ~24.5k of 48k frames/s (choppy, broken sound) and every animation ran at
 * half speed. At 250 Hz the card runs at 48k (measured 46.6k-49.5k/s). */
#define PIT_HZ          250

/* -- Keyboard ------------------------------------------------------------- */
#define KB_DATA_PORT    0x60
#define KB_STATUS_PORT  0x64
#define KB_BUF_SIZE     256

/* -- Memory ---------------------------------------------------------------
 * The heap is a static array in .bss (see heap_mem in kernel/memory.c), NOT a
 * region at KERNEL_HEAP_START -- that constant is vestigial and unused.
 * Growing KERNEL_HEAP_SIZE therefore grows the kernel image's memory footprint
 * directly, and the loader must zero all of it at boot.
 *
 * 192 MB = about 2x the measured peak (2026-09-26: 68,955 KB with twelve apps
 * open plus the compositor benchmark, 1080p; Terminal 'free' reports it).
 * Consumers: three screen-sized buffers (backbuffer + wallpaper/desktop
 * caches, 8 MB each at 1080p), the image cache (RES_BUDGET_BYTES, 32 MB),
 * unfocused-window pixel caches, DOOM's 6 MB zone, and VFS file contents.
 * It was 512 MB, which made the kernel image 554 MB and ruled out small VMs.
 * 2026-11-12: 448 MB. The browser runs whole web apps now: YouTube's scripts
 * hold ~105 MB (JS_MEM_LIMIT in web/engine/js.c is 160 MB), its Media Source
 * buffers up to 36 MB, plus the decoder, pages and images. A VM needs ~1 GB.
 * 2026-11-17: 768 MB. ChatGPT's scripts hold ~250 MB on the login page alone
 * (JS_MEM_LIMIT is now 384 MB). A VM needs ~1.3 GB; the user's has 2 GB. */
#define KERNEL_HEAP_START   0x400000    /* vestigial; heap_mem[] lives in .bss */
#define KERNEL_HEAP_SIZE    (768*1024*1024) /* 768 MB heap */

/* FLOOR for the physical frames paging_init() withholds from pmm_alloc_frame().
 * The real reservation is computed from the _kernel_end symbol emitted by
 * kernel.ld, so it always covers the actual image; this only guarantees a
 * minimum, keeping low memory the loader may have used out of circulation.
 * Do NOT treat this as "where the kernel ends" -- it no longer is. */
#define KERNEL_RESERVED_BYTES (256*1024*1024)
#define PAGE_SIZE           4096

/* -- Serial (debug) ------------------------------------------------------- */
#define COM1_PORT   0x3F8

/* -- VGA text terminal ---------------------------------------------------- */
void terminal_init(void);
void terminal_clear(void);
void terminal_setcolor(u8 color);
void terminal_putchar(char c);
void terminal_write(const char *str);
void terminal_writeln(const char *str);
void terminal_set_cursor(u32 col, u32 row);
void terminal_scroll(void);
void terminal_write_colored(const char *str, u8 color);
void kprintf(const char *fmt, ...);
int  ksprintf(char *buf, const char *fmt, ...);
int  kvsnprintf(char *out, size_t max, const char *fmt, va_list ap);

/* -- GDT / IDT ------------------------------------------------------------ */
void gdt_init(void);
void idt_init(void);
void idt_set_gate(u8 num, u32 base, u16 sel, u8 flags);
void register_interrupt_handler(u8 n, isr_handler_t h);

/* -- IRQ / ISR ------------------------------------------------------------ */
void pic_init(void);
void pic_send_eoi(u8 irq);
void irq_handler(registers_t *r);
void isr_handler(registers_t *r);

/* -- Timer ---------------------------------------------------------------- */
void timer_init(u32 hz);
u32  timer_get_ticks(void);
u32  timer_ms(void);
u64  timer_us(void);                            /* finer than a tick */
u32  timer_ms_fine(void);                       /* the same clock as timer_ms(), between the ticks too */
u32  timer_ms_up(void);                         /* timer_ms() rounded up: for the end of a wait */
void timer_wait(u32 ms);
void timer_tick_advance(void);

/* -- Keyboard driver ------------------------------------------------------ */
void keyboard_init(void);
char keyboard_getchar(void);
bool keyboard_haschar(void);
char keyboard_peekchar(void);   /* 0 if empty; does not consume */
void keyboard_flush(void);
void  keyboard_with_key(void);      /* before reading a key: the next one's modifiers count as held ... */
void  keyboard_keys_done(void);     /* ... until here */
bool  vfs_home_on_disk(void);       /* /home is kept on the disk, ext2 or not */
bool keyboard_ctrl_held(void);
bool keyboard_alt_held(void);
bool keyboard_shift_held(void);
bool keyboard_super_held(void);
bool keyboard_super_tapped(void);
void keyboard_super_use(void);
void keyboard_set_layout(u32 layout);   /* kbd_layout.h ids: 0 US, 1 UK, 2 DE, 3 Dvorak */
u32  keyboard_get_layout(void);
bool keyboard_caps_on(void);
bool keyboard_key_held(u8 code);   /* set-1 make code, +0x80 for E0 keys */

/* Machine power control (kernel/power.c). Neither returns. */
void power_shutdown(void);
void power_reboot(void);

/* -- Memory --------------------------------------------------------------- */
void  pmm_init(void);
/* -- Memory / Heap -------------------------------------------------------- */
#include "heap_types.h"

void  *kmalloc(size_t size);
void   kfree(void *ptr);
void   kheap_init(void *base, size_t size);   /* kernel/heap.c */
size_t kheap_size(void);
/* The machine's memory: what CareOS and every program hold. Files kept only to be
 * quick (the page cache) count as free: they go when somebody needs the room. */
u32    mem_total_mib(void);
u32    mem_used_mib(void);
u32    mem_used_pct(void);
u32    kmem_peak(void);
u32    kmem_largest_free(void);
void *kmemset(void *dst, int c, size_t n);
void *kmemcpy(void *dst, const void *src, size_t n);
int   kmemcmp(const void *a, const void *b, size_t n);

/* -- String utils --------------------------------------------------------- */
size_t kstrlen(const char *s);
int    kstrcmp(const char *a, const char *b);
int    kstrncmp(const char *a, const char *b, size_t n);
char  *kstrcpy(char *dst, const char *src);
char  *kstrncpy(char *dst, const char *src, size_t n);
char  *kstrcat(char *dst, const char *src);
char  *kstrchr(const char *s, int c);
char  *kstrrchr(const char *s, int c);
void   kitoa(i32 n, char *buf, int base);
void   kutoa(u32 n, char *buf, int base);
int    katoi(const char *s);

/* -- Serial debug --------------------------------------------------------- */
void serial_init(void);
void serial_putchar(char c);
void serial_write(const char *s);
void serial_log_tail(char *buf, u32 max);
void serial_log_clear(void);
__attribute__((noreturn)) void kernel_panic(u32 code, const char *msg);

/* -- VFS / Filesystem ----------------------------------------------------- */
#define FS_MAX_NODES    32768       /* all files and folders in memory, the built-in ones included */
#define FS_DIR_MAX      4096        /* in one folder */
#define FS_NAME_MAX     64
#define FS_PATH_MAX     256

/* Upper bound on a single file's heap allocation. File contents live on the
 * kernel heap (KERNEL_HEAP_SIZE); this ceiling stops one runaway
 * write from consuming it. Previously file data was a 5 MiB inline array,
 * which cost 640 MiB of BSS for the 128-node pool whether used or not. */
#define FS_FILE_MAX_BYTES (16u*1024u*1024u)

typedef enum { FS_FILE, FS_DIR } fs_node_type_t;

typedef struct fs_node {
    char            name[FS_NAME_MAX];
    fs_node_type_t  type;
    u32             size;          /* valid bytes in data */
    char           *data;          /* heap or borrowed; NULL until content exists, or, of a file on the disk, while nobody
                                      needs it: vfs_load() before a look, each time (vfs_idle lets go of it) */
    u32             capacity;      /* allocated bytes; 0 when borrowed */
    bool            data_owned;    /* false = borrowed memory, never kfree'd */
    struct fs_node *parent;
    struct fs_node **children;     /* child_cap places; moves when it grows */
    u32             child_count, child_cap;
    u32             permissions;   /* rwxrwxrwx bitmask */
    u32             inode_num;     /* ext2 inode number; 0 = in-memory only */
    bool            children_loaded;
    u32             uid, gid;      /* owner; 0/0 = root */
    u32             id;            /* this file's or folder's alone: a place in memory is used again, 0 when free */
    u32             mtime;         /* last changed, Unix seconds */
    u32             used;          /* timer_ms() when data was last needed */
} fs_node_t;

void       vfs_init(void);
void       vfs_storage_online(void);
fs_node_t *vfs_root(void);
u32        vfs_changes(void);                              /* a new number after every change to a file or folder */
void       vfs_touch(void);
fs_node_t *vfs_find(fs_node_t *dir, const char *name);
fs_node_t *vfs_mkdir(fs_node_t *parent, const char *name);
fs_node_t *vfs_mkfile(fs_node_t *parent, const char *name);
int        vfs_write(fs_node_t *f, const char *data, u32 len);
int        vfs_read(fs_node_t *f, char *buf, u32 len);
int        vfs_delete(fs_node_t *node);
fs_node_t *vfs_resolve_path(const char *path);

/* File data storage. Contents are heap-allocated on first write. A node with
 * data_owned == false borrows memory it must never free (e.g. the embedded
 * DOOM WAD living in .data). */
int         vfs_file_reserve(fs_node_t *f, u32 bytes); /* 0 ok, -1 fail */
const char *vfs_file_str(fs_node_t *f);                /* never NULL; "" if empty */
void        vfs_file_release(fs_node_t *f);
bool        vfs_load(fs_node_t *f);                    /* its content is in data (or it has none); false: cannot be read */
u32         vfs_peek(const fs_node_t *f, void *buf, u32 n);
void        vfs_idle(void);                            /* now and then, by the desktop between two frames */
bool        vfs_dir_full(const fs_node_t *d);
bool        vfs_home_lost(void);                       /* something in /home did not fit in the small store */

/* A disk nothing is on yet, made ready to hold /home. 1: go on with step; 0: done; < 0: the disk is as it was. */
bool        vfs_setup_possible(u64 *bytes);
int         vfs_setup_begin(void);
int         vfs_setup_step(void);
u32         vfs_setup_percent(void);

/* -- Paging types & flags -------------------------------------------------- */
typedef u64 pml4e_t;
typedef u64 pdpte_t;
typedef u64 pde_t;
typedef u64 pte_t;

#define PDE_PRESENT 0x001
#define PDE_RW      0x002
#define PDE_USER    0x004
#define PDE_PWT     0x008
#define PDE_PCD     0x010
#define PDE_ACCESSED 0x020
#define PDE_DIRTY   0x040
#define PDE_4MB     0x080  /* Huge page (2MB in 64-bit) */
#define PDE_GLOBAL  0x100

#define PTE_PRESENT 0x001
#define PTE_RW      0x002
#define PTE_USER    0x004
#define PTE_PWT     0x008
#define PTE_PCD     0x010

/* -- Process / Task (cooperative) ----------------------------------------- */
#define MAX_TASKS 512
typedef void (*task_func_t)(void);

typedef enum { TASK_READY, TASK_RUNNING, TASK_BLOCKED, TASK_DEAD } task_state_t;

/* Public view of a task. task_get()/task_current() hand out pointers to the
 * scheduler's private tcb_t cast to this type, so the two layouts MUST agree
 * field-for-field over this prefix. scheduler.c enforces that with
 * _Static_assert on every member; do not reorder one without the other.
 * (They previously disagreed from `state` onward, which is why `ps` printed a
 * stack pointer in its tick column.) */
typedef struct {
    u32          id;
    char         name[32];
    task_state_t state;
    u32          timeslice;
    u32          ticks_remaining;
    u32          tick_count;      /* total ticks consumed */
    u64          rsp;
    u64          cr3;
} task_t;

void task_init(void);
int  task_create(const char *name, task_func_t fn);
int  task_create_user(const char *name, u64 entry, pde_t *page_dir, int session);
void task_yield(void);
void task_block_unless(volatile bool *flag);  /* sleep until task_wake unless *flag */
void task_wake(int idx);                      /* idx as returned by task_create */
bool tasks_running(void);                     /* is the scheduler up? */
bool task_wait_irq(volatile bool *flag, u32 ms);   /* sleep until a device's interrupt set *flag, ms at most; false: it did not */
void task_wake_irq(registers_t *r, int idx);  /* from an interrupt handler, at its end: idx goes on now */
void pic_unmask(u8 irq, bool on);
bool sched_other_ready(void);
void task_set_timeslice(int idx, u32 ticks);
/* Between the two the current task has something others need (the disk, a half
 * read table): the guards that end stuck code (gui/hang.c, gui/careshell.c)
 * wait, and that time does not count. They nest. */
void task_hold(void);
void task_release(void);
bool task_held(const task_t *t);
u32  task_held_ms(const task_t *t);              /* all of it since the task began */
void task_set_high(int idx, bool on);
bool task_restart(int idx, task_func_t fn);   /* a dead kernel task, from the top */
u64  task_stack_top(int idx);
void task_set_high_priority(int idx);   /* runs the moment it is ready; must sleep most of the time */
void task_glance(bool on);
void task_sleep_until(u32 ms);          /* block until timer_ms() reaches ms */
void task_rest_until(u32 ms);           /* the same, and go first for a moment then: the desktop, to its next frame */
bool net_trylock(void);
void net_count_tx(u32 len);
void net_get_counters(u32 *rx_bytes, u32 *tx_bytes);
void net_lock(void);
void net_unlock(void);
void net_lock_drop(void);   /* lets go of it if this task has it */
__attribute__((noreturn)) void task_exit(void);
task_t *task_current(void);
void task_list(void);

/* -- Shell ---------------------------------------------------------------- */
void shell_init(void);
void shell_run(void);

/* -- Package manager ------------------------------------------------------ */
void carepkg_init(void);
void carepkg_run(const char *cmd, const char *pkg);

/* -- GUI resource cache (gui/resource_cache.c) ----------------------------
 * Declared here, not only in gui/resource_cache.h, so kernel-side code that
 * rewrites or deletes an asset file can drop the stale decode without pulling
 * gui.h into the kernel -- the same separation appdb.c keeps. Passing NULL
 * flushes the whole cache. */
void res_forget(const char *path);

/* `res` command: archives mounted, cache occupancy, and -- the line that
 * matters -- whether an icon name actually resolves to a decoded image. A theme
 * that mounts but resolves nothing draws vector glyphs and looks intentional,
 * so there is no other way to tell from the running system.
 *
 * Writes a multi-line report into `out` rather than printing, because the two
 * shells have different output sinks (terminal_write vs win_append). 512 bytes
 * is comfortably enough. */
void res_status_text(char *out, u32 max);

/* -- System info ---------------------------------------------------------- */
void sysinfo_print(void);

/* -- Care Language interpreter -------------------------------------------- */
int care_lang_exec(const char *src, u32 len);
int care_lang_exec_buf(const char *src, u32 len, char *out, u32 out_max);
u32 care_lang_builtin_count(void);
const char *care_lang_builtin_name(u32 i);
const char *care_lang_builtin_sig(u32 i);      /* e.g. "sys_alert(text)" */
u32 care_lang_pip_calls(void);                /* pip_mood/pip_say calls so far */
u32 care_lang_last_error_line(void);           /* 0 = last run was clean */
const char *care_lang_last_error(void);       /* message that goes with the line above */
void care_lang_selftest(void);               /* boot-time proof the interpreter works in the kernel */
int  care_lang_check(const char *src, u32 len);        /* parse only: 0 ok, -1 error (see last_error*) */

/* -- Startup scripts (rc.care) --------------------------------------------- */
void rc_care_run_startup(void);

/* -- Kernel main ---------------------------------------------------------- */
void kernel_main(u64 magic, u64 mbi_addr);

/* =========================================================================
 * Subsystem declarations (paging, scheduler, syscall, users, carepkg,
 * elf, drivers/rtc, drivers/pci, drivers/storage/ata, drivers/net/e1000)
 * ========================================================================= */

/* -- Paging / Virtual Memory ---------------------------------------------- */
/* Page-directory / page-table flag bits */
void  paging_init(void);
u32   pmm_alloc_frame(void);          /* below 4 GiB: for devices, and whoever keeps addresses in 32 bits */
u32   pmm_alloc_frame_high(void);     /* above it while there are any */
u32   pmm_frame_limit(void);          /* no frame number is as high as this */
void  pmm_free_frame(u32 frame);
u32   pmm_free_count(void);
u32   pmm_ram_mib(void);              /* usable RAM from the memory map */

pde_t *paging_create_dir(void);
int    paging_map(pde_t *dir, u64 virt, u64 phys, u32 flags);
void   paging_map_mmio(u32 phys_start, u32 size);
void   paging_map_framebuffer(u32 phys_start, u32 size);
void   pmm_apply_map(u64 mbi_addr);   /* after paging_init: honour the MB2 memory map */
void   paging_switch_dir(pde_t *dir);
void   paging_switch_kernel(void);
void   paging_free_dir(pde_t *dir);
u64    paging_translate(pde_t *dir, u64 virt);
/* True only if every page of [virt, virt+len) is mapped user-accessible (and
 * writable when need_write) in `dir`, checking Present/User/RW at all four
 * levels. This is the page-table-enforced replacement for guessing at address
 * ranges when validating syscall arguments. */
bool   paging_user_range_ok(pde_t *dir, u64 virt, u64 len, bool need_write);

/* User-space private address region: a dedicated PML4 slot so every
 * process gets its own physical PDPT/PD/PT frames, never aliased with the
 * kernel's shared identity map at PML4[0] or with other processes.
 * See docs/superpowers/specs/2026-07-20-per-process-address-spaces-design.md */
#define USER_PML4_INDEX   1
#define USER_CODE_BASE    ((u64)USER_PML4_INDEX << 39)     /* 0x0000008000000000 */
#define USER_CODE_MAX     (USER_CODE_BASE + 0x40000000ULL) /* +1GB: code/data */
#define TASK_STACK_PAGES  512
#define TASK_STACK_SIZE   (TASK_STACK_PAGES * PAGE_SIZE)
#define USER_STACK_TOP    (USER_CODE_MAX + TASK_STACK_SIZE)  /* stack sits right after */

/* -- Preemptive scheduler ------------------------------------------------- */
void scheduler_init(void);
u64  task_get_cr3(int tid);
bool task_has_exited(int tid);
void task_kill(int tid);
void scheduler_tick(registers_t *r);
void task_block(void);
void task_unblock(u32 id);
u64  task_current_cr3(void);

/* -- System calls --------------------------------------------------------- */
void syscall_init(void);
int  copy_from_user(void *dst, const void *user_src, u32 len);
int  copy_to_user(void *user_dst, const void *src, u32 len);

/* -- User management ------------------------------------------------------ */
/* Password hash algorithms. Records written before v4 of the on-disk userdb
 * hold a 32-bit FNV-style hash; they verify against the legacy algorithm and
 * are transparently upgraded to PBKDF2 on the next successful login. */
#define USER_HASH_LEGACY_FNV  0u
#define USER_HASH_PBKDF2_S256 1u

#define USER_PASS_HASH_LEN 32u
#define USER_SALT_LEN      16u

/* NOTE: this must stay field-for-field identical to user_rec_t in
 * kernel/users.c. apps/app_users.c and apps/app_settings.c cast the void*
 * from user_get_by_uid() to user_t*, so any layout drift is silent corruption. */
typedef struct {
    u32  uid, gid;
    char name[32];
    u8   pass_hash[USER_PASS_HASH_LEN];
    char home[64];
    char shell[32];
    bool active;
    bool is_root;
    u8   salt[USER_SALT_LEN];
    u8   failed_attempts;
    u32  lock_until_tick;
    u32  theme_pref;
    u32  font_pref;
    u32  wallpaper_pref;
    u32  mouse_pref;
    u32  clock24_pref;
    u32  taskbar_pref;
    u16  last_login_year;
    u8   last_login_month;
    u8   last_login_day;
    u8   last_login_hour;
    u8   last_login_minute;
    u8   hash_algo;
    bool must_change_password;
    /* v7 profile (start screens) */
    char display_name[32];
    u8   avatar_color;        /* 0..5, index into the avatar gradients */
    bool onboarded;           /* finished (or skipped) first-run onboarding */
    u8   onboard_step;        /* 0..3, where onboarding resumes */
} user_t;

#define USER_PREF_UNSET 0xFFFFFFFFu
typedef struct {
    u32 theme;
    u32 font;
    u32 wallpaper;
    u32 mouse_sensitivity;
    u32 clock_24h;
    u32 taskbar_centered;
} user_prefs_t;
void user_prefs_get(u32 uid, user_prefs_t *out);
void user_prefs_set_current(const user_prefs_t *p);
void users_selftest(void);

void *user_get_by_uid(u32 uid);
void        users_init(void);
int         user_login(const char *name, const char *pass);
bool        user_admin_own_password(void);       /* administrator rights take this person's own password */
int         user_admin_check(const char *pass);  /* 0, -2 wrong, -3 too many wrong ones, -1 nobody to ask */
void        user_logout(void);
const char *user_current_name(void);
u32         user_current_uid(void);
bool        user_session_active(void);
bool        user_is_root(void);
void        session_begin(u32 uid);
void        session_end(void);
bool        user_can_read(fs_node_t *node);
bool        user_can_write(fs_node_t *node);
int         user_create(const char *name, const char *pass);
int         user_register(const char *name, const char *pass);
int         user_delete(const char *name);
int         user_set_admin(const char *name, bool is_admin);
int         user_change_password(const char *name, const char *old_pass,
                                 const char *new_pass);
void        user_list(void);
void        user_set_current_theme_preference(u32 theme);
#define USER_FONT_SYSTEM_DEFAULT 0xFFFFFFFFu
void        user_set_current_font_preference(u32 index);
/* True when the logged-in account still holds a shipped bootstrap password and
 * must set a new one before reaching the desktop. */
bool        user_must_change_password(void);

/* Account enumerator for the greeter (account-picker) UI. Iterates active
 * accounts only -- guest (uid 65534) is not a stored account and is never
 * enumerated. */
u32         user_enum_count(void);

/* Profile (userdb v7). Anyone may read a profile (the login screen shows display
 * names and avatars); only the account itself or an administrator may change
 * it. The password hint is readable before sign-in, so it lives outside the
 * protected record, in /home/.careos-hints. */
typedef struct {
    char display_name[32];
    u8   avatar_color;
    bool onboarded;
    u8   onboard_step;
} user_profile_t;
bool        user_profile_get(const char *name, user_profile_t *out);
int         user_profile_set(const char *name, const user_profile_t *p);   /* 0 ok, -1 no user, -3 denied */
bool        user_hint_get(const char *name, char *out, u32 cap);
int         user_hint_set(const char *name, const char *hint);              /* "" clears */
bool        user_last_login_name(char *out, u32 cap);                       /* most recent sign-in */
bool        user_enum_at(u32 idx, u32 *uid_out, char *name_out, u32 name_cap, bool *is_root_out);

/* VFS path helper (implemented in users.c) */
void vfs_get_path(fs_node_t *node, char *buf, u32 max);

/* -- ELF loader ----------------------------------------------------------- */
int  elf_load_vfs(fs_node_t *node, const char *task_name);
int  elf_load_user(fs_node_t *node, const char *name, int session);
int  elf_load_path(const char *path, const char *task_name);
int  elf_check(fs_node_t *node);
u64  elf_entry_point(fs_node_t *node);

/* -- RTC driver ----------------------------------------------------------- */
typedef struct {
    u8  second;
    u8  minute;
    u8  hour;
    u8  day;
    u8  month;
    u16 year;
} rtc_time_t;

void rtc_init(void);
void rtc_read(rtc_time_t *t);
void rtc_format_time(const rtc_time_t *t, char *buf);   /* "HH:MM:SS"  */
void rtc_format_date(const rtc_time_t *t, char *buf);   /* "YYYY-MM-DD" */

/* -- PCI driver ----------------------------------------------------------- */
typedef struct {
    u8  bus, device, function;
    u16 vendor_id, device_id;
    u8  class_code, subclass, prog_if, revision;
    u8  header_type;
    u8  irq;
    u32 bar[6];
} pci_device_t;

void         pci_init(void);
void         pci_scan(void);
void         pci_list(void);
u32          pci_read32(u8 bus, u8 dev, u8 func, u8 offset);
u16          pci_read16(u8 bus, u8 dev, u8 func, u8 offset);
u8           pci_read8 (u8 bus, u8 dev, u8 func, u8 offset);
void         pci_write32(u8 bus, u8 dev, u8 func, u8 offset, u32 val);
pci_device_t *pci_find_class(u8 cls, u8 sub);
pci_device_t *pci_find_device(u16 vendor, u16 device);
u32           pci_device_count(void);
pci_device_t *pci_device_get(u32 idx);
const char   *pci_vendor_name(u16 vid);
const char   *pci_device_name(u16 vid, u16 did);
void          pci_claim(const pci_device_t *d, const char *driver);   /* drivers/pci_claim.c: which driver took it */
const char   *pci_claimed_by(const pci_device_t *d);                  /* NULL if none */
const char   *pci_class_label(u8 cls, u8 sub);                          /* "SATA controller", ... */

/* -- ATA / Storage driver ------------------------------------------------- */
void        ata_init(void);
bool        ata_is_present(void);
u32         ata_get_sectors(void);
const char *ata_get_model(void);
int         ata_read_sectors(u32 lba, u8 count, void *buf);
int         ata_write_sectors(u32 lba, u8 count, const void *buf);
int         ata_cached_read(u32 lba, void *buf);
int         ata_cached_write(u32 lba, const void *buf);
void        ata_cache_flush(void);
int         ata_write_quick(u32 lba, u8 count, const void *buf);
int         ata_flush(void);                                 /* what was written is on the disk: 0 */
#define CAREOS_DISK_HOMEFS_SECTORS    96u
#define CAREOS_DISK_SETTINGS_SECTORS   4u
/* 8 sectors = 4096 B, enough for MAX_USERS (16) v4 records of 198 B each
 * (3168 B) plus the header. The old value of 4 could not even hold 16 v3
 * records (2512 B > 2048 B), which users_persist_save did not bound-check. */
#define CAREOS_DISK_USERDB_SECTORS     8u
#define CAREOS_DISK_RESERVED_SECTORS  (CAREOS_DISK_HOMEFS_SECTORS + CAREOS_DISK_SETTINGS_SECTORS + CAREOS_DISK_USERDB_SECTORS)

/* -- e1000 Ethernet driver ------------------------------------------------ */
void        e1000_init(void);
bool        e1000_is_up(void);
const u8   *e1000_get_mac(void);
u32         e1000_link_mbps(void);   /* 0 = no link */
void        e1000_poll(void);

/* net_send_frame is called by net.c; e1000.c implements it */
void net_send_frame(const u8 *frame, u32 len);

/* -- Networking types (used by net.c and kernel.h consumers) --------------- */
#define MAX_SOCKETS   16
#define NET_BUF_SIZE  65536   /* per-socket RX; must hold a full TLS handshake
                               * flight (cert chain can be 4-8KB) + big records,
                               * or data is dropped and TLS/HTTP reads fail */

typedef enum { SOCK_UNUSED=0, SOCK_TCP, SOCK_UDP } sock_type_t;
typedef enum { SOCK_CLOSED=0, SOCK_SYN_SENT, SOCK_ESTABLISHED,
               SOCK_FIN_WAIT, SOCK_TIME_WAIT } sock_state_t;

typedef struct {
    sock_type_t type;
    sock_state_t state;
    u32 local_ip,  remote_ip;
    u16 local_port, remote_port;
    u32 seq, ack;
    u8  rx_buf[NET_BUF_SIZE];
    u32 rx_len;
    bool peer_closed;          /* the other end sent FIN or RST */
    u32 adv_win;               /* the receive window last advertised */
} socket_t;

/* -- Net API (net.c) ------------------------------------------------------ */
void net_init(void);
void net_poll(void);
void net_configure(u32 ip, u32 netmask, u32 gateway, const u8 *mac);
void net_set_ip(u32 ip, u32 nm, u32 gw);
int  sock_create(sock_type_t type);
int  sock_connect(int fd, u32 ip, u16 port);
int  sock_send(int fd, const u8 *data, u32 len);
int  sock_recv(int fd, u8 *buf, u32 maxlen);
void sock_close(int fd);
bool sock_alive(int fd);                  /* TCP: open at both ends */
int  sock_wait(int fd, u32 ms);           /* 1 data, 0 not yet, -1 ended */
int  dns_resolve(const char *host, u32 *out);
int  net_dhcp_renew(void);                /* asks now; 0 asked (see net_status), -1 no link */
typedef enum { NET_NO_ADAPTER = 0, NET_NO_LINK, NET_ASKING, NET_DHCP, NET_FALLBACK, NET_MANUAL } net_how_t;
typedef struct {
    net_how_t how;                        /* where the address is from; FALLBACK: no DHCP server answers */
    u32 ip, mask, gateway, dns;           /* 0: none */
    u32 left_s;                           /* of the DHCP lease */
} net_status_t;
void net_status(net_status_t *s);
u32  net_changes(void);                   /* another number whenever the status changed */
void net_set_dns_server(u32 ip);
u32  net_get_dns_server(void);
u32  net_get_gateway(void);
const char *net_last_error(void);
void net_set_error(const char *prefix, const char *detail);
void net_error_clear(void);
/* What CareOS says it is. Sites pick their markup from this string, and the
 * engine is tested against the pages a current desktop browser is given. */
#define CAREOS_HTTP_UA "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/142.0.0.0 Safari/537.36 CareOS/10"
int  http_get(const char *host, u16 port, const char *path,
              char *resp, u32 maxlen);
int  http_request(const char *host, u16 port, const char *method, const char *path, const char *headers,
                  const u8 *body, u32 body_len, char *resp, u32 maxlen);
void icmp_ping(u32 dst, u32 seq);

/* -- HTTPS/TLS (net/tls.c) ------------------------------------------------- */
int  https_get(const char *hostname, const char *path,
               char *resp_buf, u32 maxlen);
/* One request over TLS or plain TCP on a kept connection (net/tls.c). */
int  http_exchange(const char *host, u16 port, bool tls, const char *method, const char *path, const char *headers,
                   const u8 *body, u32 body_len, char *resp, u32 maxlen);
void http_close_idle(void);
/* Certificates: the host the last HTTPS attempt refused ("" if none), and the
 * user's choice to open a host anyway (until sign-out). */
extern char g_tls_cert_host[160];
void tls_allow_host(const char *host);
void tls_forget_allowed(void);
bool tls_host_allowed(const char *host);
void net_random(u8 *buf, u32 n);          /* unpredictable bytes */
u64  net_unix_time(void);                 /* seconds since 1970, 0 if the clock is not set */
u64  net_unix_from_civil(u32 year, u32 mon, u32 day, u32 hh, u32 mm, u32 ss);
int  https_request(const char *hostname, const char *method, const char *path, const char *headers,
                   const u8 *body, u32 body_len, char *resp_buf, u32 maxlen);

/* -- Crypto (net/sha256.c, net/aes_gcm.c, net/x25519.c) -------------------- */
void sha256(const u8 *data, u32 len, u8 *out);
void hmac_sha256(const u8 *key, u32 klen, const u8 *msg, u32 mlen, u8 *out);
void hkdf_extract(const u8 *salt, u32 slen, const u8 *ikm, u32 ikm_len, u8 *prk);
void hkdf_expand(const u8 *prk, const u8 *info, u32 info_len, u8 *out, u32 olen);
void x25519(u8 *out, const u8 *scalar, const u8 *point);
/* aes128_ctx_t is an opaque 176-byte struct; callers allocate u8[256] and cast */
void aes128_init(void *ctx, const u8 *key);
void aes128_gcm_encrypt(const void *ctx, const u8 *iv, const u8 *aad, u32 aad_len,
                        const u8 *plain, u32 plen, u8 *cipher, u8 *tag);
int  aes128_gcm_decrypt(const void *ctx, const u8 *iv, const u8 *aad, u32 aad_len,
                        const u8 *cipher, u32 clen, u8 *plain, const u8 *tag);

/* -- ext2 filesystem driver ----------------------------------------------- */
int  ext2_mount(void);
u32  ext2_lookup(u32 dir_ino, const char *name);
u32  ext2_path_to_inode(const char *path);
int  ext2_write_data(u32 ino_num, u32 off, const void *buf, u32 len);
u32  ext2_create_file(u32 parent_ino, const char *name);
u32  ext2_mkdir(u32 parent_ino, const char *name);
int  ext2_unlink(u32 parent_ino, const char *name);

/* -- Extra kernel helpers ------------------------------------------------- */
u32  kmem_used(void);
u32  kmem_free_bytes(void);
int  vfs_copy(fs_node_t *src, fs_node_t *dst_dir, const char *new_name);
int  vfs_rename(fs_node_t *node, const char *new_name);
int  vfs_move(fs_node_t *node, fs_node_t *new_parent, const char *new_name);
/* kernel/vfs_atomic.c: whole-file rewrite that a crash cannot tear (temp + swap). */
int  vfs_replace(fs_node_t *node, fs_node_t *new_parent, const char *new_name);   /* vfs_move, over what is there */
u32  vfs_now(void);                                          /* Unix seconds */
u32  vfs_nodes_free(void);
bool vfs_room(fs_node_t *at, u32 more, u32 size);            /* do so many more bytes last, in a file of that size? */
bool vfs_home_space(u64 *total, u64 *free_bytes);            /* of the disk /home is on; false: in memory only */
void vfs_home_batch(bool on);                                /* on: many changes, written together by vfs_home_settle */
bool vfs_home_settle(void);                                  /* true: there was something to write */
int  vfs_write_atomic(fs_node_t *f, const char *data, u32 len);
int  home_file_write_atomic(const char *name, const char *data, u32 len);   /* ~/<name> */
u32  vfs_node_count(void);
task_t *task_get(u32 id);
u32     task_count_active(void);
bool user_is_admin(u32 uid);
const char *user_current_name(void);
int  user_login(const char *name, const char *pass);
int  user_register(const char *name, const char *pass);
void user_passwd(const char *name, const char *new_pass);
bool net_is_up(void);
u32  net_get_ip(void);
void pci_list_devices(void);
bool carepkg_is_installed(const char *name);
void store_seed(void);                                   /* embedded catalog -> /system/store */
void store_remember(const char *name, const char *path); /* ~/.store: reinstall at next login */
void store_forget(const char *name);
void store_restore(void);
int  carepkg_install(const char *pkg_path);
int  carepkg_remove(const char *name);
bool carepkg_get_info(u32 idx, char *name, char *version, char *desc, char *category, bool *installed);
u32  carepkg_count(void);

/* -- Persistent system settings ------------------------------------------- */
typedef struct {
    u32 theme;
    u32 mouse_sensitivity;
    u32 boot_fast;
    u32 clock_24h;
    u32 wallpaper;
    u32 taskbar_centered;
    bool wifi_connected;
    char wifi_ssid[32];
    char wifi_pass[64];
    u32  vesa_w;
    u32  vesa_h;
    u32  font_family;
    u32  accent;
    /* v7 (start screens / shell) */
    u32  theme_mode;           /* 0 dark, 1 light, 2 auto (07:00 light, 19:00 dark) */
    u32  glass_alpha_pct;      /* 40..100, 100 = token alphas as designed */
    u32  reduce_transparency;  /* 0/1 */
    u32  dock_position;        /* 0 bottom, 1 left, 2 right */
    u32  dock_autohide;        /* 0/1 */
    u32  brightness_pct;       /* 10..100 */
    u32  dnd;                  /* 0/1 */
    i32  tz_offset_min;        /* local time = UTC + this; default -420 (UTC-7) */
} careos_settings_t;

void settings_init(void);
const careos_settings_t *settings_get(void);
void settings_set_theme(u32 theme);
void settings_set_mouse_sensitivity(u32 pct);
void settings_set_boot_fast(bool enabled);
void settings_set_clock_24h(bool enabled);
void settings_set_wallpaper(u32 wallpaper);
void settings_set_accent(u32 accent);
void settings_set_taskbar_centered(bool centered);
void settings_set_wifi_profile(const char *ssid, const char *pass, bool connected);
void settings_set_vesa_mode(u32 w, u32 h);
void settings_set_font_family(u32 index);
void settings_set_theme_mode(u32 mode);       /* 0 dark, 1 light, 2 auto */
void settings_set_tz_offset(i32 minutes);
void settings_set_glass(u32 alpha_pct, bool reduce);
void settings_set_dock(u32 position, bool autohide);
void settings_set_brightness(u32 pct);
void settings_set_dnd(bool on);
bool settings_auto_theme_dark(u32 local_hour);  /* the auto rule: dark before 07:00 and from 19:00 */
void settings_apply_prefs(const user_prefs_t *p);
void settings_capture_to_current_user(void);

/* -- Pipes ---------------------------------------------------------------- */
#define PIPE_BUF_SIZE 4096

typedef struct {
    char buf[PIPE_BUF_SIZE];
    u32  len;
    bool closed;
} pipe_t;

pipe_t *pipe_create(void);
int     pipe_write(pipe_t *p, const char *data, u32 len);
int     pipe_read(pipe_t *p, char *out, u32 maxlen);
void    pipe_close(pipe_t *p);
void    pipe_reset(pipe_t *p);

/* -- Signals -------------------------------------------------------------- */
#define SIGINT  2
#define SIGKILL 9
#define SIGUSR1 10
#define SIGTERM 15
#define SIGUSR2 12

void signal_send(u32 task_id, u32 sig);

/* -- Wait queues / IPC hooks (kernel/ipc.c, scheduler.c) ------------------- */
int  task_self_index(void);
void task_block_timed(u32 deadline_ms);
void task_block_fine(u32 deadline_ms);          /* the same, to the millisecond: a program's own wait (timer_ms_fine) */
u32  task_sig_pending(int idx);
void task_sig_clear(int idx, u32 mask);
u32  task_slots_used(void);
bool task_is_user_idx(int idx);

/* Linux personality support (kernel/linux/, scheduler.c). A task is either a
 * CareOS program (int 0x80) or a Linux program (the syscall instruction). */
#define TASK_PERS_CAREOS 0
#define TASK_PERS_LINUX  1
int   task_personality(void);                  /* of the current task */
void  task_set_linux(int idx, u64 user_rsp, void *lx);
int   task_create_frame(const char *name, pde_t *dir, int session, const registers_t *frame, u64 fs_base, void *lx);
int   task_slots(void);                        /* slots in use (dead ones included) */
bool  task_slot_dead(int idx);
void  task_slot_hold(u32 slot, bool on);   /* keep a Linux pid's slot from reuse until it is reaped */
bool task_slots_spare(u32 n);
void *task_slot_lx(int idx);                   /* NULL unless a Linux task */
int   task_current_idx(void);
int   task_current_session(void);
void  task_set_cr3(u64 cr3);                   /* current task: new address space, loaded now */
void *task_lx(void);                           /* current task's lx_proc_t, NULL if CareOS */
void  task_set_fs_base(u64 base);              /* current task; writes MSR_FS_BASE too */
u64   task_fs_base(void);
void  task_set_gs_base(u64 base);
u64   task_gs_base(void);
void  lx_proc_free(void *lx);                  /* kernel/linux/lx_exec.c */
extern u64 lx_kstack_top;                      /* kernel stack top of the running task */
void ipc_task_exit(int idx);               /* idempotent per-task IPC cleanup */
void ipc_signal_notify(int idx, u32 sig);  /* wake a task blocked in an IPC wait */
void paging_unmap_user(pde_t *dir, u64 virt);   /* clear a PTE without freeing its frame */
void kb_push_char(char c);

/* -- BGA / VESA mode switching -------------------------------------------- */
typedef struct {
    u16         w, h;
    const char *label;
} vesa_mode_t;

void        vesa_init(void);
int         vesa_set_mode(u16 w, u16 h);
u32         vesa_mode_count(void);
vesa_mode_t vesa_mode_get(u32 idx);
u16         vesa_current_w(void);
u16         vesa_current_h(void);

/* -- Chunked HTTP --------------------------------------------------------- */
void http_decode_chunked(char *buf, u32 len, u32 *out_len);

/* GDT / GDT pointer -- exposed so scheduler.c can install the TSS */
extern u64         gdt[8];
extern gdt_ptr_t   gdt_ptr;

/* GDT segment selectors */
#define GDT_USER_CODE_SEG  0x18   /* ring-3 code (index 3, RPL=0 for gate) */
#define GDT_USER_DATA_SEG  0x20   /* ring-3 data */
#define GDT_TSS_SEG        0x28   /* TSS (index 5) */
#define GDT_USER_CODE_RPL3 0x1B   /* ring-3 code selector with RPL=3 — for iret frames */
#define GDT_USER_DATA_RPL3 0x23   /* ring-3 data selector with RPL=3 — for iret frames and segment regs */


/* -- VMSVGA graphics driver (drivers/vmsvga.c) ---------------------------- */
bool gpu_init(u32 fb_addr, u32 w, u32 h, u32 pitch);   /* false => stay on GRUB/VBE fb */
bool gpu_active(void);
u32  gpu_caps(void);
u32  gpu_vram_bytes(void);
u32  gpu_pitch(void);                                   /* device bytes-per-line, 0 if down */
bool gpu_set_mode(u32 w, u32 h);
void gpu_update_rect(i32 x, i32 y, i32 w, i32 h);
bool gpu_copy_rect(i32 sx, i32 sy, i32 dx, i32 dy, i32 w, i32 h);
void gpu_flush(void);
void gpu_sync(void);
bool gpu_gmr_bind(void *buf, size_t bytes, u32 pitch);   /* register the CPU backbuffer as GMR 0 */
void gpu_gmr_unbind(void);
bool gpu_gmr_active(void);
bool gpu_blit_rect(i32 x, i32 y, i32 w, i32 h);        /* host pulls the rect from the GMR */
/* -- VirtIO-GPU 2D driver (drivers/virtio_gpu.c): QEMU's virtio-vga --------- */
bool vgpu_init(u32 fb_addr);                            /* false => stay on GRUB/VBE fb */
u32 *vgpu_boot_display(u32 *w, u32 *h);                 /* no usable fb: a RAM screen only this card shows */
bool vgpu_active(void);
bool vgpu_bound(void);
bool vgpu_bind(u32 *buf, u32 w, u32 h);                 /* the back buffer becomes the scanout */
void vgpu_unbind(void);
bool vgpu_present_rect(i32 x, i32 y, i32 w, i32 h);     /* queue transfer + flush of one rect */
void vgpu_end_frame(void);                              /* doorbell, then wait for the host */
void vgpu_kick(void);                                   /* doorbell only: wait in vgpu_settle */
void vgpu_settle(void);                                 /* wait for a kicked frame, if any */
void vgpu_handoff(void);                                /* reset: the VGA framebuffer shows again */
/* -- CareHub prefs: keyboard layout and first-run privacy choices (kernel/carehub_cfg.c) -- */
fs_node_t *carehub_home_file(const char *name, bool create);   /* ~/<name> of the signed-in user, or NULL */
void carehub_cfg_load(void);                                   /* applies the saved keyboard layout */
void carehub_cfg_save(void);
u32  carehub_setup_flags(void);                                /* bit0: timeline question answered */
void carehub_setup_set(u32 flags);

#include "cred.h"

#endif /* KERNEL_H */
