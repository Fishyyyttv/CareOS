.section .text.start,"ax"
.global _start
_start:
    xor %ebp, %ebp
    and $-16, %rsp
    call main
    mov %eax, %ebx
    mov $1, %eax
    int $0x80
    ud2
.section .note.GNU-stack,"",@progbits
