; 64-bit user-space CRT0
; Entry delivered by the kernel trampoline with RSP pointing to argc/argv/envp
[bits 64]

extern main
extern exit
extern __stack_chk_guard

section .bss
align 16
__crt_tcb:
    resb 64

section .text
global _start
_start:
    ; Initialize minimal SysV x86_64 TCB so %fs:0x28 (-fstack-protector-strong)
    ; reads __stack_chk_guard without faulting.
    lea rdi, [rel __crt_tcb]
    mov [rdi], rdi                      ; self-pointer at %fs:0x0
    mov rax, [rel __stack_chk_guard]
    mov [rdi + 0x28], rax               ; stack canary at %fs:0x28
    mov eax, 162                        ; SYS_SET_TLS
    xor esi, esi
    xor edx, edx
    syscall

    ; Stack is already 16-byte aligned by kernel (RSP % 16 == 8 at entry)
    mov rdi, [rsp]                      ; argc
    lea rsi, [rsp + 8]                  ; argv = &argv[0]
    call main
    mov rdi, rax                        ; exit(code)
    call exit
