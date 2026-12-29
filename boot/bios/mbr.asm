; BIOS/EDD entry for raw Live media and the installed Boot partition.
; Relocate before reading the same 4 KiB stage that El Torito loads.
bits 16
org 0x600
    cli
    xor ax, ax
    mov ss, ax
    mov sp, 0x7c00
    mov ds, ax
    mov es, ax
    cld
    mov si, sp
    mov di, 0x600
    mov cx, 256
    rep movsw
    jmp 0:relocated
relocated:
    sti
    mov [drive], dl
    mov eax, [loader]
    mov [dap + 8], eax
    mov si, dap
    mov ah, 0x42
    int 0x13
    jc failed
    ; Pass absolute 512-byte LBA and optional profile in the boot info
    ; table's reserved bytes. Never patch the on-disk ISO.
    mov si, loader
    mov di, 0x7c00 + 24
    mov cx, 18
    cld
    rep movsw
    mov dl, [drive]
    jmp 0:0x7c00
failed:
    int 0x18
    jmp $
drive: db 0
align 4
dap: db 16, 0
    dw 8, 0x7c00, 0
    dq 0

    times 352-($-$$) db 0
    times 32 db 0               ; Live ID
    db 'CIELISO1'
loader: dd 0
    times 32 db 0               ; ASCII root UUID, installed only
    dd 0, 0                     ; payload and sector CRC32
    times 510-($-$$) db 0
    dw 0xaa55
