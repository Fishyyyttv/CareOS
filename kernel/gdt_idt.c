/* =============================================================================
 * CareOS - kernel/gdt_idt.c
 * Global Descriptor Table and Interrupt Descriptor Table setup for x86_64
 * ============================================================================= */
#include "kernel.h"
#include "crash.h"
#include "klog.h"

/* ── GDT ──────────────────────────────────────────────────────────────────── */
/* In x86_64, code/data segments are mostly 8 bytes, but TSS is 16 bytes.
   We'll use a simple layout: 0=null, 1=kcode, 2=kdata, 3=ucode, 4=udata, 5=TSS(16-byte) */
u64 gdt[8]; 
gdt_ptr_t gdt_ptr;

static void gdt_set_entry(int i, u64 base, u32 limit, u8 access, u8 gran) {
    gdt[i] = (limit & 0xFFFF);
    gdt[i] |= ((base & 0xFFFF) << 16);
    gdt[i] |= ((base & 0xFF0000) << 16);
    gdt[i] |= ((u64)access << 40);
    gdt[i] |= (((u64)(limit >> 16) & 0x0F) << 48);
    gdt[i] |= ((u64)(gran & 0xF0) << 48);
    gdt[i] |= ((base >> 24) << 56);
}

static void gdt_set_tss(int i, u64 base, u32 limit) {
    gdt_set_entry(i, base, limit, 0x89, 0x40);
    gdt[i+1] = (base >> 32);
}

void gdt_init(void) {
    gdt_ptr.limit = (u16)(sizeof(gdt) - 1);
    gdt_ptr.base  = (u64)&gdt;

    gdt[0] = 0; // Null
    gdt_set_entry(1, 0, 0xFFFFFFFF, 0x9A, 0x20); // Kernel Code (L=1)
    gdt_set_entry(2, 0, 0xFFFFFFFF, 0x92, 0x00); // Kernel Data
    gdt_set_entry(3, 0, 0xFFFFFFFF, 0xFA, 0x20); // User Code (L=1)
    gdt_set_entry(4, 0, 0xFFFFFFFF, 0xF2, 0x00); // User Data

    __asm__ volatile (
        "lgdt %0\n"
        "pushq $0x08\n"
        "pushq $1f\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "mov %%ax, %%ss\n"
        : : "m"(gdt_ptr) : "rax", "memory"
    );
}

/* ── IDT ──────────────────────────────────────────────────────────────────── */
static idt_entry_t idt[IDT_ENTRIES];
static idt_ptr_t   idt_ptr;
static isr_handler_t isr_handlers[IDT_ENTRIES];

void idt_set_gate64(u8 num, u64 base, u16 sel, u8 flags) {
    idt[num].base_low  = (u16)(base & 0xFFFF);
    idt[num].selector  = sel;
    idt[num].ist       = 0;
    idt[num].flags     = flags;   /* DPL from the caller: only int3/into and the syscall gate are user-callable */
    idt[num].base_mid  = (u16)((base >> 16) & 0xFFFF);
    idt[num].base_high = (u32)((base >> 32) & 0xFFFFFFFF);
    idt[num].reserved  = 0;
}

void register_interrupt_handler(u8 n, isr_handler_t h) {
    isr_handlers[n] = h;
}

/* ── ISR / IRQ stubs (64-bit ASM) ─────────────────────────────────────────── */

__asm__ (
    ".macro PUSH_ALL\n"
    "  push %rax; push %rbx; push %rcx; push %rdx\n"
    "  push %rsi; push %rdi; push %rbp; push %r8\n"
    "  push %r9;  push %r10; push %r11; push %r12\n"
    "  push %r13; push %r14; push %r15\n"
    ".endm\n"
    ".macro POP_ALL\n"
    "  pop %r15; pop %r14; pop %r13; pop %r12\n"
    "  pop %r11; pop %r10; pop %r9;  pop %r8\n"
    "  pop %rbp; pop %rdi; pop %rsi; pop %rdx\n"
    "  pop %rcx; pop %rbx; pop %rax\n"
    ".endm\n"
);

#define ISR_NOERR(num) \
    void isr##num##_stub(void); \
    __asm__( \
        ".global isr"#num"_stub\n" \
        "isr"#num"_stub:\n" \
        "  pushq $0\n" \
        "  pushq $"#num"\n" \
        "  jmp isr_common_stub\n" \
    );

#define ISR_ERR(num) \
    void isr##num##_stub(void); \
    __asm__( \
        ".global isr"#num"_stub\n" \
        "isr"#num"_stub:\n" \
        "  pushq $"#num"\n" \
        "  jmp isr_common_stub\n" \
    );

#define IRQ(num, mapped) \
    void irq##num##_stub(void); \
    __asm__( \
        ".global irq"#num"_stub\n" \
        "irq"#num"_stub:\n" \
        "  pushq $0\n" \
        "  pushq $"#mapped"\n" \
        "  jmp irq_common_stub\n" \
    );

__asm__ (
    ".global isr_common_stub\n"
    "isr_common_stub:\n"
    "  PUSH_ALL\n"
    "  mov %rsp, %rdi\n"
    "  call isr_handler\n"
    "  POP_ALL\n"
    "  add $16, %rsp\n"
    "  iretq\n"
);

__asm__ (
    "irq_common_stub:\n"
    "  PUSH_ALL\n"
    "  mov %rsp, %rdi\n"
    "  call irq_handler\n"
    "  POP_ALL\n"
    "  add $16, %rsp\n"
    "  iretq\n"
);

/* Exception stubs 0-19 */
ISR_NOERR(0)  ISR_NOERR(1)  ISR_NOERR(2)  ISR_NOERR(3)
ISR_NOERR(4)  ISR_NOERR(5)  ISR_NOERR(6)  ISR_NOERR(7)
ISR_ERR(8)    ISR_NOERR(9)  ISR_ERR(10)   ISR_ERR(11)
ISR_ERR(12)   ISR_ERR(13)   ISR_ERR(14)   ISR_NOERR(15)
ISR_NOERR(16) ISR_ERR(17)   ISR_NOERR(18) ISR_NOERR(19)

/* IRQ stubs 0-15 */
IRQ(0,32)  IRQ(1,33)  IRQ(2,34)  IRQ(3,35)
IRQ(4,36)  IRQ(5,37)  IRQ(6,38)  IRQ(7,39)
IRQ(8,40)  IRQ(9,41)  IRQ(10,42) IRQ(11,43)
IRQ(12,44) IRQ(13,45) IRQ(14,46) IRQ(15,47)

static const char *exception_msgs[] = {
    "Division By Zero", "Debug", "Non Maskable Interrupt", "Breakpoint",
    "Into Detected Overflow", "Out of Bounds", "Invalid Opcode", "No Coprocessor",
    "Double Fault", "Coprocessor Segment Overrun", "Bad TSS", "Segment Not Present",
    "Stack Fault", "General Protection Fault", "Page Fault", "Unknown Interrupt",
    "Coprocessor Fault", "Alignment Check", "Machine Check", "Reserved"
};

static void handle(registers_t *r);
void isr_handler(registers_t *r) {
    handle(r);
    if ((r->cs & 3) == 3) { extern void task_to_user(registers_t *r); task_to_user(r); }
}
static void handle(registers_t *r) {
    u64 cr2; __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));      /* now: another task's fault may come in between */
    if (r->int_no < 20) {
        klog_fault_regs(r);   /* register dump into the persistent log ring */
        /* Linux programs: demand paging and copy-on-write (kernel/linux/lx_vm.c). */
        /* Also a kernel copy into a Linux program's memory (CR0.WP): fill or copy the page, retry. */
        if (r->int_no == 14 && task_personality() == TASK_PERS_LINUX) {
            extern bool lx_fault(registers_t *r, u64 addr, u64 err);
            if (lx_fault(r, cr2, r->err_code)) return;
        }
        if ((r->cs & 3) == 3 && task_personality() == TASK_PERS_LINUX) {   /* to the program's handler */
            extern bool lx_signal_fault(registers_t *r, int sig, i32 code, u64 addr);
            static const u8 sig_of[20] = { 8, 5, 11, 5, 11, 11, 4, 8, 11, 11, 11, 11, 7, 11, 11, 11, 8, 7, 11, 8 };
            int sig = sig_of[r->int_no];
            i32 code = 0x80; u64 addr = 0;                                   /* SI_KERNEL */
            if (r->int_no == 14) { addr = cr2; code = (r->err_code & 1) ? 2 : 1; }
            else if (r->int_no == 0) { code = 1; addr = r->rip; }            /* FPE_INTDIV */
            else if (r->int_no == 6) { code = 2; addr = r->rip; }            /* ILL_ILLOPN */
            if (lx_signal_fault(r, sig, code, addr)) return;
        }
        /* Ring-3 fault: kill only the offending process (never returns). */
        if ((r->cs & 3) == 3) { klog_user_crash(r); crash_user_fault(r); }
        /* Ring-0 fault inside a user task's syscall: kill that task too. */
        crash_kernel_fault_try_recover(r);
        /* trust: a fault inside a built-in app's callback unwinds to its guard
         * point (gui/appguard.c) instead of halting the machine. */
        { extern bool appguard_fault(registers_t *r); if (appguard_fault(r)) return; }
        /* The same for CareShell, the desktop's own UI (gui/careshell.c): its task
         * ends and starts again. */
        { extern bool careshell_fault(registers_t *r); if (careshell_fault(r)) return; }
    }
    if (isr_handlers[r->int_no]) {
        isr_handlers[r->int_no](r);
    } else if (r->int_no < 20) {
        serial_write("[EXCEPTION] ");
        serial_write(exception_msgs[r->int_no]);
        serial_write("\n");
        crash_panic(0x100u + (u32)r->int_no, exception_msgs[r->int_no], r, r->rip);
    }
}

/* ── PIC ─────────────────────────────────────────────────────────────────── */
void pic_init(void) {
    outb(PIC1_CMD,  0x11); io_wait();
    outb(PIC2_CMD,  0x11); io_wait();
    outb(PIC1_DATA, 0x20); io_wait();
    outb(PIC2_DATA, 0x28); io_wait();
    outb(PIC1_DATA, 0x04); io_wait();
    outb(PIC2_DATA, 0x02); io_wait();
    outb(PIC1_DATA, 0x01); io_wait();
    outb(PIC2_DATA, 0x01); io_wait();
    outb(PIC1_DATA, 0xFC);
    outb(PIC2_DATA, 0xFF);
}

void pic_unmask(u8 irq, bool on) {
    u16 port = irq < 8 ? PIC1_DATA : PIC2_DATA; u8 bit = (u8)(1u << (irq & 7));
    outb(port, on ? (u8)(inb(port) & ~bit) : (u8)(inb(port) | bit));
}
void pic_send_eoi(u8 irq) {
    if (irq >= 8) outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

/* The EOI must be sent BEFORE the handler runs, not after. scheduler_tick()
 * is registered on IRQ0 and context-switches away mid-handler, so it never
 * returns here for the interrupted task -- the EOI would be deferred until
 * that task is scheduled back in. The PIC's in-service bit for IRQ0 then
 * stays set forever, it stops delivering timer interrupts, and the only
 * remaining way to reach the scheduler is a voluntary task_yield(). A ring-3
 * task that spins without yielding (tests/ring3_isolate_a.asm) is then never
 * preempted and the whole system wedges -- which is why boot hung before
 * Stage 4 and never brought up the framebuffer or GUI.
 *
 * Acking early is safe: these are interrupt gates (0x8E), so IF is clear for
 * the whole handler and no nested IRQ can be delivered before the iretq. */
void irq_handler(registers_t *r) {
    u8 irq = (u8)(r->int_no - IRQ0);
    pic_send_eoi(irq);
    if (isr_handlers[r->int_no])
        isr_handlers[r->int_no](r);
    if ((r->cs & 3) == 3 && task_personality() == TASK_PERS_LINUX) {      /* signals for a busy loop */
        extern void lx_signal_deliver(registers_t *r);
        lx_signal_deliver(r);
    }
}

void idt_init(void) {
    idt_ptr.limit = (u16)(sizeof(idt) - 1);
    idt_ptr.base  = (u64)idt;

    kmemset(idt, 0, sizeof(idt));
    kmemset(isr_handlers, 0, sizeof(isr_handlers));

    #define SET_ISR(n) idt_set_gate64(n, (u64)isr##n##_stub, GDT_CODE_SEG, 0x8E)
    #define SET_IRQ(n, m) idt_set_gate64(m, (u64)irq##n##_stub, GDT_CODE_SEG, 0x8E)

    SET_ISR(0);  SET_ISR(1);  SET_ISR(2);  SET_ISR(3);
    SET_ISR(4);  SET_ISR(5);  SET_ISR(6);  SET_ISR(7);
    SET_ISR(8);  SET_ISR(9);  SET_ISR(10); SET_ISR(11);
    SET_ISR(12); SET_ISR(13); SET_ISR(14); SET_ISR(15);
    SET_ISR(16); SET_ISR(17); SET_ISR(18); SET_ISR(19);
    idt[3].flags = 0xEE; idt[4].flags = 0xEE;     /* int3 and into stay usable from ring 3 (debuggers) */

    SET_IRQ(0,32);  SET_IRQ(1,33);  SET_IRQ(2,34);  SET_IRQ(3,35);
    SET_IRQ(4,36);  SET_IRQ(5,37);  SET_IRQ(6,38);  SET_IRQ(7,39);
    SET_IRQ(8,40);  SET_IRQ(9,41);  SET_IRQ(10,42); SET_IRQ(11,43);
    SET_IRQ(12,44); SET_IRQ(13,45); SET_IRQ(14,46); SET_IRQ(15,47);

    pic_init();

    __asm__ volatile ("lidt %0" : : "m"(idt_ptr));
    __asm__ volatile ("sti");
}

/* Backward compatibility for idt_set_gate if used elsewhere with u32 */
void idt_set_gate(u8 num, u32 base, u16 sel, u8 flags) {
    idt_set_gate64(num, (u64)base, sel, flags);
}

/* SMP: load the BSP's GDT/IDT on an application processor. */
void cpu_load_tables(void) {
    __asm__ volatile (
        "lgdt %0\n"
        "pushq $0x08\n"
        "pushq $1f\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "mov %%ax, %%ss\n"
        : : "m"(gdt_ptr) : "rax", "memory");
    __asm__ volatile ("lidt %0" : : "m"(idt_ptr));
}
