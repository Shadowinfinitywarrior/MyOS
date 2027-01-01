; Stage2 bootloader for MyOS
; Loaded at 0x8000 in real mode
; Loads kernel from disk to 0x100000, enables long mode, jumps to kernel

org 0x9000
bits 16

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0xA000
    sti

    ; Enable A20 line (mask bit 0 so we never trigger fast reset)
    in al, 0x92
    or al, 2
    and al, 0xFE
    out 0x92, al

    ; Enter Unreal Mode to give FS a 4GB segment limit in real mode
    cli
    lgdt [unreal_gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp $+2
    mov bx, 0x08
    mov fs, bx
    and al, 0xFE
    mov cr0, eax
    jmp $+2
    xor bx, bx
    sti

    ; Reset the disk controller before the first read.
    mov ah, 0
    mov dl, 0x80
    int 0x13

    ; Setup DAP for 32-sector (16 KB) reads to low staging buffer at 0x2000:0 = 0x20000
    mov byte [0x7e20], 16
    mov byte [0x7e20+1], 0
    mov word [0x7e20+2], 32        ; 32 sectors = 16 KB per read
    mov word [0x7e20+4], 0x0000    ; Offset 0
    mov word [0x7e20+6], 0x2000    ; Segment 0x2000 -> physical 0x20000
    mov dword [0x7e20+12], 0

    mov ebx, 66                    ; Starting LBA sector (kernel on disk)
    mov edi, 0x100000              ; Target physical memory: 1 MB
    mov ecx, 256                   ; 256 loops * 16 KB = 4096 KB (4 MB max kernel)
.read_loop:
    mov dword [0x7e20+8], ebx
    pushad
    mov dl, 0x80
    mov si, 0x7e20
    mov ah, 0x42
    int 0x13
    popad
    jc hang

    ; Ensure FS still carries the 4GB flat limit after BIOS int 13h
    push ecx
    push eax
    push ebx
    cli
    lgdt [unreal_gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp $+2
    mov bx, 0x08
    mov fs, bx
    and al, 0xFE
    mov cr0, eax
    jmp $+2
    sti
    pop ebx
    pop eax
    pop ecx

    ; Copy 16 KB chunk from low staging buffer (0x20000) to fs:[edi] (>= 1MB).
    ; Both source and destination MUST use FS because DS has a 64KB real-mode
    ; limit (reading [esi] at 0x20000 causes #GP on KVM and real CPUs).
    push ecx
    mov esi, 0x20000
    mov ecx, 4096                  ; 4096 dwords = 16 KB
.copy_chunk:
    mov eax, [fs:esi]
    mov [fs:edi], eax
    add esi, 4
    add edi, 4
    dec ecx
    jnz .copy_chunk
    pop ecx

    add ebx, 32
    dec ecx
    jnz .read_loop

a20:

    ; --- E820 memory map ---
    xor ebx, ebx
    mov edx, 0x534D4150      ; 'SMAP'
    mov edi, 0x5000
    xor esi, esi             ; entry count
.e820_loop:
    mov ecx, 24
    mov eax, 0x0000E820
    int 0x15
    jc .e820_done
    cmp eax, edx
    jne .e820_done
    inc esi
    add edi, ecx
    test ebx, ebx
    jnz .e820_loop
.e820_done:
    ; store entry count at 0x4FFC
    mov dword [0x4FFC], esi
    ; store pointer at 0x4FF8 for kernel to read
    mov dword [0x4FF8], 0x5000

    ; Disable interrupts and setup GDT for 64-bit
    cli
    lgdt [gdt_descriptor]

    ; Debug after lgdt

    ; Enable protected mode
    mov eax, cr0
    or eax, 1
    mov cr0, eax

    ; Debug before jump

    jmp 0x08:pm_start

hang:
    cli
    hlt
    jmp hang

align 4
unreal_gdt:
    dq 0
    ; 16-bit flat data descriptor (base 0, limit 4GB, G=1, D/B=0, RW)
    dw 0xFFFF
    dw 0x0000
    db 0x00
    db 0x92
    db 0x8F
    db 0x00
unreal_gdt_end:

unreal_gdt_desc:
    dw unreal_gdt_end - unreal_gdt - 1
    dd unreal_gdt

bits 32
pm_start:
    ; Debug entering protected mode
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000
    cld

    ; Enable PAE and SSE (OSFXSR=bit9, OSXMMEXCPT=bit10)
    mov eax, cr4
    or eax, 0x20
    or eax, 0x200
    or eax, 0x400
    mov cr4, eax

    ; Enable FPU (set MP=bit1, clear EM=bit2)
    mov eax, cr0
    and eax, 0xFFFFFFFB
    or eax, 0x2
    mov cr0, eax

    ; Setup page tables
    ; PML4 at 0x1000
    ; PDPT at 0x2000
    ; PD at 0x3000
    ; Zero them
    xor eax, eax
    mov edi, 0x1000
    mov ecx, 4096/4
    rep stosd
    mov edi, 0x2000
    mov ecx, 4096/4
    rep stosd
    mov edi, 0x3000
    mov ecx, 4096/4
    rep stosd

    ; Debug after zeroing

    ; PML4[0] = PDPT | present|write
    mov dword [0x1000], 0x2003
    mov dword [0x1004], 0

    ; PDPT[0] = PD | present|write
    mov dword [0x2000], 0x3003
    mov dword [0x2004], 0

    ; Map first 1GB with 2MB pages? Let's use 2MB pages for simplicity.
    ; PD entries: each entry maps 2MB
    ; For i = 0..511, map 2MB*i
    xor ecx, ecx
.map_loop:
    mov eax, ecx
    shl eax, 21           ; 2MB * i
    or eax, 0x83          ; present, writable, huge
    mov [0x3000 + ecx*8], eax
    inc ecx
    cmp ecx, 512
    jl .map_loop

    ; Debug after map loop

    ; Load CR3
    mov eax, 0x1000
    mov cr3, eax

    ; Debug after CR3

    ; Enable long mode via EFER
    mov ecx, 0xC0000080
    rdmsr
    or eax, 256          ; LME
    wrmsr

    ; Debug after LME

    ; Enable paging
    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    ; Debug before jump

    ; Far jump to 64-bit code
    jmp 0x18:long_mode

bits 64
long_mode:
    ; Early serial debug
    ; Reload segments
    cli                          ; No IDT is loaded yet: one stray IRQ = #GP -> triple fault
    mov ax, 0x20
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov rsp, 0x900000
    ; Kernel was already loaded directly to 0x100000 in Unreal Mode


    ; Call kernel at 0x100000 (call pushes 8 bytes, aligning stack for ABI)
    mov rax, 0x100000
    call rax
    
    cli
    hlt

gdt:
    dq 0
    ; 32-bit code descriptor for protected mode
    dw 0xFFFF
    dw 0
    db 0
    db 0x9A
    db 0xCF
    db 0
    ; 32-bit data descriptor
    dw 0xFFFF
    dw 0
    db 0
    db 0x92
    db 0xCF
    db 0
    ; 64-bit code descriptor
    dw 0xFFFF
    dw 0
    db 0
    db 0x9A
    db 0xAF
    db 0
    ; 64-bit data descriptor
    dw 0xFFFF
    dw 0
    db 0
    db 0x92
    db 0xCF
    db 0

gdt_descriptor:
    dw $ - gdt - 1
    dd gdt

