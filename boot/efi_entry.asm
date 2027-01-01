; UEFI Entry Point in Assembly
; This ensures the Microsoft x64 calling convention is used correctly

[bits 64]
[global efi_main]
[extern efi_main_c]

section .text
; UEFI entry point: efi_main(ImageHandle, SystemTable)
; Microsoft x64 calling convention:
;   RCX = ImageHandle (1st arg)
;   RDX = SystemTable (2nd arg)
;   R8, R9 = 3rd, 4th args
;   Stack: 32 bytes shadow space + 16-byte alignment

efi_main:
    ; Save callee-saved registers & force 16-byte aligned RSP + 32B shadow space
    push rbp
    mov rbp, rsp
    push rbx
    push r12
    push r13
    push r14
    push r15

    and rsp, -16
    sub rsp, 32

    ; Call the C implementation (RCX = ImageHandle, RDX = SystemTable)
    call efi_main_c

    ; Restore callee-saved registers and original RSP
    lea rsp, [rbp - 40]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret