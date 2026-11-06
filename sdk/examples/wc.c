#include "care.h"
/* A small source port of the word-count algorithm, using the SDK's stream IO. */
int main(void) {
    char buf[128]; long n, lines = 0, words = 0, bytes = 0; int in_word = 0;
    while ((n = care_read(0, buf, sizeof buf)) > 0) {
        bytes += n;
        for (long i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n') lines++;
            if (c == ' ' || c == '\n' || c == '\t' || c == '\r') in_word = 0;
            else if (!in_word) { words++; in_word = 1; }
        }
    }
    if (n < 0) return 1;
    care_print_int(lines); care_puts(" lines, ");
    care_print_int(words); care_puts(" words, ");
    care_print_int(bytes); care_puts(" bytes\n");
    return 0;
}
