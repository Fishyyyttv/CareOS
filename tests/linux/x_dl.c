/* What a browser does in ~/Downloads, and what CareOS makes of it
 * (kernel/linux/lx_dl.c): run in a session at the desktop, by qa/linux/desk/downloads.txt. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (errno %d)\n", __LINE__, #c, errno); fflush(stdout); fails++; } } while (0)
static char buf[65536], at[600];
static void fill(char c, long n) { memset(buf, c, sizeof buf); (void)n; }
static int put(const char *name, char c, long size) {
    int fd = open(name, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return -1;
    fill(c, 0);
    for (long k; size > 0; size -= k) { k = size < (long)sizeof buf ? size : (long)sizeof buf; if (write(fd, buf, k) != k) return -1; }
    return fd;
}
static int linked(const char *name) { ssize_t n = readlink(name, at, sizeof at - 1); at[n < 0 ? 0 : n] = 0; return n > 0; }
static int soon(const char *name) { for (int i = 0; i < 300; i++) { if (linked(name)) return 1; usleep(100000); } return 0; }
static int holds(const char *name, char c, long size) {
    struct stat st; if (stat(name, &st) || st.st_size != size) return 0;
    int fd = open(name, O_RDONLY); long n = 0; ssize_t k;
    while ((k = read(fd, buf, sizeof buf)) > 0) { for (ssize_t i = 0; i < k; i++) if (buf[i] != c) return 0; n += k; }
    close(fd);
    return n == size;
}
int main(void) {
    struct stat st; char dir[300], big[90];
    CHECK(!stat(getenv("HOME"), &st) && (st.st_mode & 07777) == 0700 && st.st_uid == getuid());
    snprintf(dir, sizeof dir, "%s/Downloads", getenv("HOME"));
    mkdir(dir, 0755); CHECK(!chdir(dir));
    /* As Firefox: an empty file with the name, the data in a .part, which then takes the name. */
    CHECK(!close(put("report.pdf", 0, 0)));
    int fd = put("report.Xy12.pdf.part", 'r', 3000000);
    sleep(4); CHECK(!linked("report.pdf") && !linked("report.Xy12.pdf.part"));
    CHECK(!close(fd) && !rename("report.Xy12.pdf.part", "report.pdf"));
    /* One that is still open is not finished, however long it takes. */
    fd = put("slow.bin", 's', 1000); sleep(4); CHECK(!linked("slow.bin"));
    CHECK(soon("report.pdf")); printf("[dl] %s\n", at); CHECK(strstr(at, "/Downloads/report.pdf") && holds("report.pdf", 'r', 3000000));
    CHECK(write(fd, buf, 0) == 0 && !close(fd)); CHECK(soon("slow.bin") && holds("slow.bin", 's', 1000));
    /* The same name again, once the program has forgotten the first. */
    CHECK(!unlink("report.pdf") && !close(put("report.pdf", 'q', 500)));
    CHECK(soon("report.pdf")); printf("[dl] %s\n", at); CHECK(strstr(at, "/report (1).pdf") && holds("report.pdf", 'q', 500));
    /* A name longer than CareOS has, the most it takes, and more than that. */
    memset(big, 'n', 80); strcpy(big + 80, ".txt");
    CHECK(!close(put(big, 'l', 77))); CHECK(soon(big) && strlen(strrchr(at, '/') + 1) == 63 && strstr(at, "n.txt") && holds(big, 'l', 77));
    CHECK(!close(put("most.bin", 'm', 16 << 20))); CHECK(soon("most.bin") && holds("most.bin", 'm', 16 << 20));
    CHECK(!close(put("more.iso", 'i', (16 << 20) + 1))); sleep(6); CHECK(!linked("more.iso") && holds("more.iso", 'i', (16 << 20) + 1));
    /* The folder is full (downloads.txt put 4071 files there, 4096 is the most): the rest stays here. */
    int in = 0; for (int i = 0; i < 34; i++) { char n[20]; snprintf(n, sizeof n, "f%d", i); CHECK(!close(put(n, 'f', 10))); }
    sleep(9); for (int i = 0; i < 34; i++) { char n[20]; snprintf(n, sizeof n, "f%d", i); in += linked(n); CHECK(holds(n, 'f', 10)); }
    printf("[dl] %d of 34 taken in\n", in); CHECK(in > 5 && in < 34);
    /* Many more: each is looked at once, not again and again. */
    for (int i = 0; i < 70; i++) { char n[20]; snprintf(n, sizeof n, "g%d", i); CHECK(!close(put(n, 'g', 10))); }
    sleep(14);
    printf(fails ? "[dl] bad\n" : "[dl] good\n");
    return fails != 0;
}
