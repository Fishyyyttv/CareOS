#include "care.h"
static unsigned bss[64];
int main(void) {
    for (unsigned i = 0; i < 64; i++) if (bss[i]) return 1;
    if (care_write(1, (void *)0x100000, 16) != -14) return 2;
    if (care_read(0, (void *)0x100000, 16) != -14) return 3;
    if (care_open("/etc/passwd", CARE_WRITE) != -13) return 4;
    if (care_open("/home/user/../../etc/passwd", CARE_WRITE) >= 0) return 5;
    int fd = care_open("/home/user/sdk-test.txt", CARE_WRITE | CARE_CREATE);
    if (fd < 0 || care_write(fd, "test\n", 5) != 5 || care_close(fd)) return 6;
    fd = care_open("/home/user/sdk-test.txt", CARE_READ);
    char buf[8];
    if (fd < 0 || care_read(fd, buf, sizeof buf) != 5 || buf[0] != 't') return 7;
    if (care_write(fd, "x", 1) != -9) return 8;
    care_close(fd);
    if (care_read(fd, buf, 1) != -9) return 9;
    care_puts("ABI checks passed\n");
    return 37;
}
