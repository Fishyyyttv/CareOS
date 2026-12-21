/* CareOS file permissions apply to Linux programs. The selftest runs this as
 * an ordinary user (uid 4242) after making x_secret 0600 and x_private/ 0700,
 * both owned by root. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); return 1; } } while (0)
int main(void) {
    struct stat st;
    CHECK(getuid() == 4242);
    CHECK(open("/careos/System/linux/x_secret", O_RDONLY) == -1 && errno == EACCES);
    CHECK(stat("/careos/System/linux/x_secret", &st) == 0);              /* stat needs only search on the path */
    CHECK(access("/careos/System/linux/x_secret", R_OK) == -1 && errno == EACCES);
    CHECK(opendir("/careos/System/linux/x_private") == NULL && errno == EACCES);
    CHECK(chdir("/careos/System/linux/x_private") == -1 && errno == EACCES);
    CHECK(stat("/careos/System/linux/x_private/inner", &st) == -1 && errno == EACCES);
    CHECK(open("/careos/System/linux/exit42", O_RDONLY) >= 0);           /* ordinary files still open */
    /* review 1: what an fd may do is fixed by how it was opened */
    char b[64];
    int pf = open("/careos/System/linux/x_secret", O_PATH);
    CHECK(pf >= 0);
    CHECK(pread(pf, b, 4, 0) == -1 && errno == EBADF);
    CHECK(read(pf, b, 4) == -1 && errno == EBADF);
    CHECK(mmap(0, 4096, PROT_READ, MAP_PRIVATE, pf, 0) == MAP_FAILED && errno == EBADF);
    close(pf);
    int rf = open("/tmp/x_rootfile", O_RDONLY);                      /* root's, 0644, on tmpfs */
    CHECK(rf >= 0);
    CHECK(mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, rf, 0) == MAP_FAILED && errno == EACCES);
    char *m = mmap(0, 4096, PROT_READ, MAP_SHARED, rf, 0);
    CHECK(m != MAP_FAILED && m[0] == 'r');
    CHECK(mprotect(m, 4096, PROT_READ | PROT_WRITE) == -1 && errno == EACCES);
    munmap(m, 4096); close(rf);
    int wf = open("/tmp/x_wonly", O_WRONLY);                         /* root's, 0622: others may only write */
    CHECK(wf >= 0);
    CHECK(pread(wf, b, 4, 0) == -1 && errno == EBADF);
    CHECK(mmap(0, 4096, PROT_READ, MAP_PRIVATE, wf, 0) == MAP_FAILED && errno == EACCES);
    close(wf);
    int od = open("/tmp", O_PATH | O_DIRECTORY);
    CHECK(od >= 0 && syscall(SYS_getdents64, od, b, sizeof b) == -1 && errno == EBADF);
    CHECK(fchmod(od, 0777) == -1 && errno == EBADF);
    close(od);
    puts("PASS");
    return 0;
}
