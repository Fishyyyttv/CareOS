/* Ring-3 privileged instruction: expect #GP -> SIGSEGV, status 139. */
int main(void) { __asm__ volatile("cli"); return 0; }
