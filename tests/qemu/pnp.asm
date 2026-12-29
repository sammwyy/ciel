; Stand-in for the PnP BIOS read-only system-node calls at 0000:8a40.
bits 16
org 0
    db '$PnP', 0x10, 0x21
    dw 0
    db 0xd3                     ; 33-byte installation checksum
    dd 0
    dw 0x8a40, 0
    times 0x40-($-$$) db 0
    push bp
    mov bp, sp
    push es
    push di
    push bx
    push cx
    push si
    les di, [bp+8]
    cmp word [bp+6], 0
    jne .get
    mov byte [es:di], 2
    les di, [bp+12]
    mov word [es:di], audio_end-audio
    jmp .ok
.get:
    mov ax, 0x84
    cmp word [bp+6], 1
    jne .done
    cmp word [bp+16], 1
    jne .done
    mov si, 0x8a00 + serial
    mov bl, 5
    cmp byte [es:di], 0
    je .copy
    cmp byte [es:di], 5
    jne .done
    mov si, 0x8a00 + audio
    mov bl, 0xff
.copy:
    mov [es:di], bl
    les di, [bp+12]
    mov cx, [cs:si]
    cs rep movsb
.ok:
    xor ax, ax
.done:
    pop si
    pop cx
    pop bx
    pop di
    pop es
    pop bp
    retf

serial:
    dw audio-serial
    db 0, 0x41, 0xd0, 5, 1, 7, 0, 0, 0, 0
    db 0x4b, 0xf8, 3, 8, 0x22, 16, 0, 0x79, 0, 0x79, 0, 0x79, 0
audio:
    dw audio_end-audio
    db 5, 0x0e, 0x8c, 0, 0x31, 4, 1, 0, 0, 0
    db 0x47, 1, 0x20, 2, 0x20, 2, 1, 16, 0x22, 32, 0
    db 0x2a, 2, 0, 0x2a, 32, 2, 0x79, 0, 0x79, 0, 0x79, 0
audio_end:
