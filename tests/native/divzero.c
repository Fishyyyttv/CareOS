/* Ring-3 divide-by-zero: expect SIGFPE, exit status 136. */
int main(void) {
    volatile unsigned a = 1, b = 0, q;
    __asm__ volatile("xor %%edx,%%edx; divl %2" : "=a"(q) : "0"(a), "r"(b) : "edx");
    return (int)q;
}
