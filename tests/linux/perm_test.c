/* CareOS file permissions apply to Linux programs. The selftest runs this as
 * an ordinary user (uid 4242) after making x_secret 0600 and x_private/ 0700,
 * both owned by root. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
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
    puts("PASS");
    return 0;
}
