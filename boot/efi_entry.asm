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
    ; Allocate shadow space (32 bytes) and align stack to 16 bytes
    ; On entry, RSP is 8-byte aligned (return address pushed by caller)
    ; We need to make it 16-byte aligned before calling C function
    sub rsp, 40              ; 32 bytes shadow space + 8 for alignment

    ; Save non-volatile registers that we'll use
    push rbx
    push r12
    push r13
    push r14
    push r15

    ; Call the C implementation
    ; RCX and RDX already contain the arguments
    call efi_main_c

    ; Restore non-volatile registers
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx

    ; Restore stack
    add rsp, 40

    ; Return to UEFI firmware
    ret