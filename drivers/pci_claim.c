/* drivers/pci_claim.c -- which driver took which PCI device (Monitor's
 * Devices tab). Drivers call pci_claim() once they own a device. */
#include "kernel.h"

#define CLAIM_MAX 32
static struct { u8 bus, dev, fn; const char *drv; } s_claim[CLAIM_MAX];
static u32 s_nclaim;

void pci_claim(const pci_device_t *d, const char *driver) {
    if (!d || !driver) return;
    for (u32 i = 0; i < s_nclaim; i++)
        if (s_claim[i].bus == d->bus && s_claim[i].dev == d->device && s_claim[i].fn == d->function) { s_claim[i].drv = driver; return; }
    if (s_nclaim >= CLAIM_MAX) return;
    s_claim[s_nclaim].bus = d->bus; s_claim[s_nclaim].dev = d->device; s_claim[s_nclaim].fn = d->function;
    s_claim[s_nclaim].drv = driver;
    s_nclaim++;
}

const char *pci_claimed_by(const pci_device_t *d) {
    if (!d) return NULL;
    for (u32 i = 0; i < s_nclaim; i++)
        if (s_claim[i].bus == d->bus && s_claim[i].dev == d->device && s_claim[i].fn == d->function) return s_claim[i].drv;
    return NULL;
}

const char *pci_class_label(u8 cls, u8 sub) {
    switch (cls) {
    case 0x00: return "Unclassified";
    case 0x01:
        switch (sub) { case 0x01: return "IDE controller"; case 0x06: return "SATA controller"; case 0x08: return "NVMe controller"; default: return "Storage controller"; }
    case 0x02: return sub == 0x00 ? "Ethernet" : "Network controller";
    case 0x03: return sub == 0x00 ? "VGA display" : "Display controller";
    case 0x04:
        switch (sub) { case 0x01: return "Audio device"; case 0x03: return "HD Audio"; default: return "Multimedia"; }
    case 0x05: return "Memory controller";
    case 0x06:
        switch (sub) { case 0x00: return "Host bridge"; case 0x01: return "ISA bridge"; case 0x04: return "PCI bridge"; case 0x80: return "Bridge"; default: return "Bridge"; }
    case 0x07: return "Communication controller";
    case 0x08: return "System peripheral";
    case 0x0C:
        switch (sub) { case 0x03: return "USB controller"; case 0x05: return "SMBus"; default: return "Serial bus"; }
    case 0x0D: return "Wireless controller";
    default: return "Device";
    }
}
