; Microsoft x64 ABI: RCX = kernel entry, RDX = boot_info_t below 1 MiB.
; Firmware identity maps the application. Leave long mode only after the
; far return selects a 32-bit segment, then turn paging and PAE off.
bits 64
default rel
section .text
global enter_kernel
enter_kernel:
    cli
    cld
    mov ebx, edx
    mov edi, ecx
    lgdt [gdtr]
    push qword 8
    lea rax, [compat]
    push rax
    retfq
bits 32
compat:
    mov ax, 16
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov eax, cr0
    and eax, 0x7fffffff
    mov cr0, eax
    mov ecx, 0xc0000080
    rdmsr
    and eax, ~0x100
    wrmsr
    mov eax, cr4
    and eax, ~0x20
    mov cr4, eax
    mov eax, 0x4349454c
    jmp edi
align 8
gdt:
    ; Pre-set Accessed: firmware maps this code page read-only.
    dq 0, 0x00cf9b000000ffff, 0x00cf93000000ffff
gdtr:
    dw gdtr - gdt - 1
    dq gdt
