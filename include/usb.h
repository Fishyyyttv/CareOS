/* CareOS - include/usb.h : USB (xHCI) host stack, HID input and mass storage. */
#ifndef CAREOS_USB_H
#define CAREOS_USB_H
#include "kernel.h"

void usb_init(void);            /* find xHCI, enumerate ports, bring up HID + storage */
void usb_poll_irq(void);        /* called from the 1 kHz timer IRQ: drains the event ring */
void usb_quiesce(void);         /* stop the controller (before reboot / power off) */
bool usb_available(void);
u32  usb_device_count(void);

/* USB mass storage (bulk-only transport, SCSI transparent), 512-byte blocks. */
bool usbstor_present(void);
u32  usbstor_sectors(void);
const char *usbstor_model(void);
int  usbstor_read(u32 lba, u32 count, void *buf);          /* 0 on success */
int  usbstor_write(u32 lba, u32 count, const void *buf);   /* 0 on success */

/* Input sinks implemented by the PS/2 drivers so USB devices share their queues. */
void keyboard_feed_scancode(u8 set1_byte);
void mouse_inject(i32 dx, i32 dy, u8 buttons, i32 wheel);
void mouse_inject_abs(u32 x, u32 y, u8 buttons, i32 wheel);   /* 0..32767 */
#endif
