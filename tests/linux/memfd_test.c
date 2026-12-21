/* memfd_create with seals, and fallocate: what Wayland clients pass their pictures in. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("  FAIL %d: %s (errno %d)\n", __LINE__, #c, errno); } } while (0)
#define ERR(c, e) do { errno = 0; long r_ = (long)(c); if (r_ != -1 || errno != (e)) { fails++; printf("  FAIL %d: %s = %ld, errno %d\n", __LINE__, #c, r_, errno); } } while (0)
int main(void) {
    int fd = memfd_create("pool", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    CHECK(fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC) && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR);
    struct stat st; CHECK(fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 0);
    CHECK(ftruncate(fd, 10000) == 0 && fstat(fd, &st) == 0 && st.st_size == 10000);
    char *m = mmap(0, 10000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); CHECK(m != MAP_FAILED);
    pid_t p = fork(); if (!p) { strcpy(m + 5000, "child"); _exit(0); }
    int w; waitpid(p, &w, 0); CHECK(!strcmp(m + 5000, "child"));
    char b[8] = { 0 }; CHECK(pread(fd, b, 6, 5000) == 6 && !strcmp(b, "child"));
    CHECK(fcntl(fd, F_GET_SEALS) == 0 && fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) == 0 && fcntl(fd, F_GET_SEALS) == F_SEAL_SHRINK);
    ERR(ftruncate(fd, 4096), EPERM); CHECK(ftruncate(fd, 20000) == 0);
    CHECK(fcntl(fd, F_ADD_SEALS, F_SEAL_GROW) == 0); ERR(ftruncate(fd, 30000), EPERM); ERR(pwrite(fd, "x", 1, 25000), EPERM);
    ERR(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE), EBUSY);                 /* it is mapped for writing */
    CHECK(munmap(m, 10000) == 0 && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SEAL) == 0);
    ERR(pwrite(fd, "x", 1, 0), EPERM); ERR((long)mmap(0, 4096, PROT_WRITE, MAP_SHARED, fd, 0), EPERM); ERR(fcntl(fd, F_ADD_SEALS, F_SEAL_GROW), EPERM);
    m = mmap(0, 10000, PROT_READ, MAP_PRIVATE, fd, 0); CHECK(m != MAP_FAILED && !strcmp(m + 5000, "child")); munmap(m, 10000);
    int plain = memfd_create("plain", 0); CHECK(plain >= 0 && !(fcntl(plain, F_GETFD) & FD_CLOEXEC) && fcntl(plain, F_GET_SEALS) == F_SEAL_SEAL);
    ERR(fcntl(plain, F_ADD_SEALS, F_SEAL_WRITE), EPERM); ERR(memfd_create("x", 0x8000), EINVAL);
    CHECK(fallocate(plain, 0, 0, 9000) == 0 && fstat(plain, &st) == 0 && st.st_size == 9000);
    CHECK(fallocate(plain, FALLOC_FL_KEEP_SIZE, 0, 90000) == 0 && fstat(plain, &st) == 0 && st.st_size == 9000);
    CHECK(posix_fallocate(plain, 0, 100) == 0 && fstat(plain, &st) == 0 && st.st_size == 9000);
    ERR(fallocate(plain, 0, 0, 0), EINVAL); int pp[2]; CHECK(pipe(pp) == 0); ERR(fallocate(pp[1], 0, 0, 10), ESPIPE); ERR(fcntl(pp[0], F_GET_SEALS), EINVAL);
    printf(fails ? "memfd_test: %d failed\n" : "memfd_test: ok\n", fails);
    return fails != 0;
}
