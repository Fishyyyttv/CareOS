#include "care.h"
int main(void) {
    care_puts("Hello from a separately compiled CareOS program!\n");
    care_puts("Process ID: "); care_print_int(care_pid()); care_puts("\n");
    char *text = care_alloc(32);
    if (!text) return 2;
    text[0] = 'O'; text[1] = 'K'; text[2] = '\n';
    care_write(1, text, 3);
    return 0;
}
