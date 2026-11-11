/* Kernel write attempt from ring 3: touch a kernel page directly. */
int main(void) { *(volatile int *)0x200000 = 1; return 0; }
