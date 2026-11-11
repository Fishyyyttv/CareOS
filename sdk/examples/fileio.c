/* File I/O: write a file in the account's home, read it back, compare. */
#include "care.h"
int main(void) {
    care_require(CARE_FEAT_FILES | CARE_FEAT_HOME, "fileio");
    char path[128];
    int n = care_home_path(path, sizeof path, "sdk-fileio.txt");
    if (n < 0) { care_printf("home path failed: %s\n", care_strerror(n)); return 1; }
    static const char msg[] = "written by the CareOS SDK\n";
    long rc = care_write_file(path, msg, sizeof msg - 1);
    if (rc < 0) { care_printf("write %s failed: %s\n", path, care_strerror((int)rc)); return 1; }
    char back[64];
    long got = care_read_file(path, back, sizeof back - 1);
    if (got < 0) { care_printf("read failed: %s\n", care_strerror((int)got)); return 1; }
    back[got] = 0;
    care_printf("wrote %lu bytes to %s\n", (unsigned long)(sizeof msg - 1), path);
    care_printf("read back %ld bytes: %s", got, back);
    /* Negative-path demonstration: a missing file reports -ENOENT. */
    int fd = care_open("/System/does-not-exist", CARE_O_READ);
    care_printf("open missing -> %d (%s)\n", fd, care_strerror(fd));
    return got >= (long)(sizeof msg - 1) ? 0 : 3;
}
