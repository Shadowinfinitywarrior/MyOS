;=====================================================
; SMP AP Trampoline Code - x86-64
; Loaded at physical address 0x8000 (below 1MB)
; APs start in real mode, enter protected mode, then long mode.
;=====================================================

[bits 16]
[org 0x8000]

TRAMPOLINE_START:
    cli
    cld

    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax

    lgdt [TRAMPOLINE_GDT_PTR]

    mov eax, cr0
    or eax, 1
    mov cr0, eax

    jmp 0x08:protected_ap_entry

[bits 32]
protected_ap_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Kernel page tables are already active on the BSP; APs share CR3.
    ; The PML4 frame is below 4 GiB, so the low dword is sufficient here.
    mov eax, [AP_CR3]
    mov cr3, eax

    ; PAE is required for the 4-level tables. OSFXSR/OSXMMEXCPT are needed
    ; before APs run kernel code that uses FXSAVE/FXRSTOR.
    mov eax, cr4
    or eax, 0x620
    mov cr4, eax

    ; Long mode enable + syscall enable + NX support.
    mov ecx, 0xC0000080
    rdmsr
    or eax, 0x100 | 0x800 | 0x1
    wrmsr

    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    ; Far jump into 64-bit mode. CS=0x18 is the trampoline's 64-bit code
    ; descriptor; the kernel's own GDT/IDT are loaded after the switch.
    jmp 0x18:long_mode_ap

[bits 64]
long_mode_ap:
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    lidt [AP_IDT_PTR]

    mov rsp, [AP_STACK_PTR]
    ; Pass the local APIC id in RDI (ap_main's argument) and flag readiness
    ; so the BSP's poll loop sees AP_READY_FLAG instead of timing out.
    mov rdi, [AP_APIC_ID]
    mov rax, [AP_ENTRY]
    mov rbx, [AP_READY_FLAG]
    mov dword [rbx], 1
    jmp rax

    cli
    hlt
    jmp $ - 2

; Pad so the BSP can write the parameter block at fixed offsets without
; depending on assembler layout details.
times 0x100 - ($ - TRAMPOLINE_START) db 0

align 8
AP_STACK_PTR:   dq 0
AP_CR3:         dq 0
AP_IDT_PTR:     dw 0
                dq 0
align 8
AP_ENTRY:       dq 0
AP_READY_FLAG:  dq 0
AP_APIC_ID:     dq 0

align 8
TRAMPOLINE_GDT:
    dq 0
    ; 32-bit code (protected-mode bootstrap)
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0xCF, 0x00
    ; 32-bit data
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0xCF, 0x00
    ; 64-bit code
    dw 0xFFFF, 0x0000
    db 0x00, 0x9A, 0xAF, 0x00
    ; 64-bit data
    dw 0xFFFF, 0x0000
    db 0x00, 0x92, 0xCF, 0x00
TRAMPOLINE_GDT_END:

TRAMPOLINE_GDT_PTR:
    dw TRAMPOLINE_GDT_END - TRAMPOLINE_GDT - 1
    dd TRAMPOLINE_GDT

TRAMPOLINE_END:
