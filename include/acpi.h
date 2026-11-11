/* CareOS - include/acpi.h : ACPI power management (RSDP/FADT/S5, reset). */
#ifndef CAREOS_ACPI_H
#define CAREOS_ACPI_H
#include "kernel.h"

void acpi_init(void);          /* locate RSDP -> RSDT/XSDT -> FADT, parse _S5_ */
bool acpi_available(void);     /* FADT found and PM1a_CNT usable               */
void acpi_shutdown(void);      /* S5 soft-off; returns only if every path failed */
void acpi_reboot(void);        /* FADT reset register; returns only on failure   */
#endif
