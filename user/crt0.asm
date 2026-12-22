; 64-bit user-space CRT0
; Entry delivered by the kernel trampoline with RSP pointing to argc/argv/envp
; Stack layout (from kernel process_create_user_inner):
;   [rsp] = argc (uint64_t)
;   [rsp+8] = argv[0] (uint64_t*)
;   ... argv[argc] = NULL
;   [rsp+8*(argc+1)] = envp[0] (uint64_t*)
;   ... envp[envc] = NULL
;   auxv follows
[bits 64]

extern main
extern exit

global _start
_start:
    ; Stack is already 16-byte aligned by kernel (RSP % 16 == 8 at entry,
    ; kernel builds arg data with 16-byte alignment)
    mov rdi, [rsp]           ; argc
    lea rsi, [rsp + 8]       ; argv = &argv[0]
    ; envp is at rsp + 8 + 8*(argc+1) but we don't pass it to main for now
    call main
    mov rdi, rax               ; exit(code)
    call exit
;    hlt   -- removed to avoid exception 13 in user mode