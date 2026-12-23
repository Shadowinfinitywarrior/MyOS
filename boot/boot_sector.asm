org 0x7c00
bits 16

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    sti

    mov [drive_num], dl

    ; DAP at 0x7e00
    ; Load stage2 (1 sector) from LBA 1 to 0x8000
    mov word [0x7e00 + 2], 1
    mov byte [0x7e00], 16
    mov dword [0x7e00 + 4], 0x8000
    mov dword [0x7e00 + 8], 1
    mov dword [0x7e00 + 12], 0

    mov dl, [drive_num]
    mov si, 0x7e00
    mov ah, 0x42
    int 0x13
    jc error

    ; Jump to stage2 at 0x8000
    jmp 0x0000:0x8000

error:
    cli
.hang:
    hlt
    jmp .hang

drive_num: db 0

times 510 - ($ - $$) db 0
dw 0xAA55
