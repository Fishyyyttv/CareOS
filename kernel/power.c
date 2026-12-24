/* =============================================================================
 * CareOS - kernel/power.c
 * Machine power control: shut down and reboot.
 *
 * Shutdown: flush the kernel log, mark ext2 clean, flush disk caches, quiesce
 * audio + USB DMA, then ACPI S5 (FADT PM1a/b_CNT with the _S5_ sleep type, see
 * kernel/acpi.c). If ACPI is missing or the write is ignored, fall back to the
 * emulator shutdown ports (QEMU/Bochs/VirtualBox).
 * Reboot: same preparation, then FADT RESET_REG, 8042 pulse, port 0xCF9, and
 * finally a triple fault. Every path ends in a halt loop so a failure never
 * runs into garbage.
 * ============================================================================= */
#include "kernel.h"
#include "ext2.h"
#include "acpi.h"
#include "usb.h"
#include "audio_mixer.h"

extern int klog_flush(void);
extern void lx_home_stop(void);

/* Common orderly-shutdown steps (log, filesystem clean flag, quiesce DMA). */
static void power_prepare(void) {
    lx_home_stop();      /* what Linux programs wrote */
    vfs_home_settle();
    klog_flush();
    ext2_mark_clean();   /* orderly shutdown: set VALID_FS so next boot skips fsck */
    __asm__ volatile("cli");
    ata_cache_flush();
    audio_hw_quiesce();
    usb_quiesce();
}

void power_shutdown(void) {
    serial_write("  [power] shutdown requested\n");
    power_prepare();
    acpi_shutdown();         /* real ACPI S5 */
    outw(0x0604, 0x2000);    /* QEMU >= 2.0 ACPI PM1a_CNT (also if no ACPI table) */
    outw(0xB004, 0x2000);    /* Bochs / older QEMU                                */
    outw(0x4004, 0x3400);    /* VirtualBox                                        */
    outw(0x8900, 0x5300);    /* APM-style "Shutdown" string port used by some VMs */
    serial_write("  [power] shutdown failed; halting\n");
    for (;;) __asm__ volatile("hlt");
}

void power_reboot(void) {
    serial_write("  [power] reboot requested\n");
    power_prepare();
    acpi_reboot();                                   /* FADT reset register */
    /* 8042 keyboard-controller reset line. */
    for (u32 i = 0; i < 100000 && (inb(0x64) & 0x02); i++) inb(0x80);
    outb(0x64, 0xFE);
    for (u32 i = 0; i < 1000000; i++) inb(0x80);
    /* PCI reset control register: soft then hard reset. */
    outb(0xCF9, 0x02); outb(0xCF9, 0x06);
    for (u32 i = 0; i < 1000000; i++) inb(0x80);
    /* Last resort: load an empty IDT and fault -> triple fault -> CPU reset. */
    struct { u16 limit; u64 base; } __attribute__((packed)) idt = { 0, 0 };
    __asm__ volatile("lidt %0; int3" : : "m"(idt));
    for (;;) __asm__ volatile("hlt");
}
