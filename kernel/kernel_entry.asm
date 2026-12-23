[bits 64]
[global _start]
[extern kernel_main_64]
[extern boot_info_set]

section .text
_start:
    cli
    mov rax, 0x900000
    mov rsp, rax

    ; RDI contains boot_info_t* from UEFI loader (System V AMD64 ABI)
    test rdi, rdi
    jz .no_boot_info
    push rdi
    call boot_info_set
    pop rdi
.no_boot_info:
    jmp kernel_main_64

section .bss
align 16
kernel_stack_bottom:
    resb 16384
kernel_stack_top:
