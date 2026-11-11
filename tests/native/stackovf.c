/* Runaway recursion off the end of the user stack: #PF -> SIGSEGV. */
static int __attribute__((noinline)) deep(volatile char *p, int n) {
    volatile char pad[1024]; pad[0] = (char)n; pad[1023] = p ? p[0] : 0;
    return deep(pad, n + 1) + pad[7];
}
int main(void) { return deep(0, 0); }
