#include "care.h"
int main(void) {
    care_puts("Hello from a separately compiled CareOS program!\n");
    care_printf("Process ID: %d\n", care_pid());
    care_printf("Kernel ABI %u.%u, features 0x%x\n",
                care_abi_version() >> 16, care_abi_version() & 0xFFFF, care_abi_features());
    char *text = care_alloc(32);
    if (!text) return 2;
    text[0] = 'O'; text[1] = 'K'; text[2] = '\n';
    care_write(1, text, 3);
    return 0;
}
