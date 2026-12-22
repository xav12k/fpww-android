/* Runs 32-bit code natively inside this 64-bit process: copied to low memory by test.c, uses only absolute addresses.
 * STATE = 0x10010000: in regs +0 (8 dwords), eflags +32, fx image +512; out regs +64, eflags +96, fx image +1024;
 * saved rsp +128; far pointer to the 32-bit code +136; a small stack ends at +0x8000. */
    .text
    .globl stub_start, stub_end, stub_back
stub_start:
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, 0x10010080
    mov $0x2b, %eax
    mov %eax, %ds
    mov %eax, %es
    fxrstor 0x10010200
    mov $0x10018000, %esp
    mov 0x10010020, %eax
    push %rax
    popfq
    mov 0x10010000, %eax
    mov 0x10010004, %ecx
    mov 0x10010008, %edx
    mov 0x1001000c, %ebx
    mov 0x10010010, %esp
    mov 0x10010014, %ebp
    mov 0x10010018, %esi
    mov 0x1001001c, %edi
    ljmp *0x10010088
stub_back:
    mov %eax, 0x10010040
    mov %ecx, 0x10010044
    mov %edx, 0x10010048
    mov %ebx, 0x1001004c
    mov %esp, 0x10010050
    mov %ebp, 0x10010054
    mov %esi, 0x10010058
    mov %edi, 0x1001005c
    mov $0x10018000, %esp
    pushfq
    pop %rax
    mov %eax, 0x10010060
    cld
    fxsave 0x10010400
    fninit
    mov 0x10010080, %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    ret
stub_end:
    .section .note.GNU-stack,"",@progbits
