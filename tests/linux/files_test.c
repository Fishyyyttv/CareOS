/* Read-only file access over the CareOS VFS. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); return 1; } } while (0)
int main(void) {
    DIR *d = opendir("/careos/System");
    CHECK(d != NULL);
    int found = 0; struct dirent *e;
    while ((e = readdir(d))) if (!strcmp(e->d_name, "linux") && e->d_type == DT_DIR) found = 1;
    closedir(d);
    CHECK(found);
    struct stat st;
    CHECK(stat("/careos/System/linux/exit42", &st) == 0);
    CHECK(S_ISREG(st.st_mode) && st.st_size > 0);
    CHECK(stat("/careos/System/linux", &st) == 0 && S_ISDIR(st.st_mode));
    int fd = open("/careos/System/linux/exit42", O_RDONLY);
    CHECK(fd >= 3);
    char b[4];
    CHECK(read(fd, b, 4) == 4 && !memcmp(b, "\x7f" "ELF", 4));
    CHECK(lseek(fd, 1, SEEK_SET) == 1 && read(fd, b, 3) == 3 && !memcmp(b, "ELF", 3));
    CHECK(pread(fd, b, 1, 0) == 1 && b[0] == 0x7f);
    CHECK(fstat(fd, &st) == 0 && S_ISREG(st.st_mode));
    CHECK(close(fd) == 0);
    CHECK(read(fd, b, 1) == -1 && errno == EBADF);
    CHECK(open("/nope", O_RDONLY) == -1 && errno == ENOENT);
    CHECK(open("/careos/System/x", O_WRONLY | O_CREAT, 0644) == -1 && errno == EROFS);
    char cwd[64];
    CHECK(getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/"));
    CHECK(chdir("/careos/System/linux") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/careos/System/linux"));
    CHECK(access("exit42", R_OK) == 0 && access("../linux/./exit42", F_OK) == 0);
    CHECK(access("missing", F_OK) == -1 && errno == ENOENT);
    char exe[128]; ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    CHECK(n > 0); exe[n] = 0;
    CHECK(!strcmp(exe, "/careos/System/linux/files_test"));
    puts("PASS");
    return 0;
}
