; BIOS El Torito loader. The ISO boot information table supplies the boot
; image LBA; the remaining sectors contain just the kernel and AP code.
bits 16
org 0x7c00

%define BOOT_INFO       0x5000
%define BOOT_VERSION    (BOOT_INFO + 4)
%define BOOT_COUNT      (BOOT_INFO + 8)
%define BOOT_RSDP       (BOOT_INFO + 20)
%define BOOT_CMDLINE    (BOOT_INFO + 24)
%define BOOT_MEMORY     (BOOT_INFO + 152)
%define BOOT_FB         (BOOT_INFO + 3260)
%define BOOT_SIZE       3284
%define VBE_CONTROLLER  0x6000
%define VBE_MODE        0x6200
%define BOOT_MAX_MAP    128
%define BOUNCE_SEGMENT  0x1000
%define BOUNCE_ADDRESS  0x10000
%define CIEL_MAGIC     0x4349454c

    jmp 0:entry
    times 8-($-$$) db 0
    dd 0                        ; El Torito primary volume descriptor LBA
boot_image_lba:
    dd 0                        ; patched by xorriso -boot-info-table
    dd 0                        ; boot image byte size
    dd 0                        ; boot image checksum
    times 64-($-$$) db 0

entry:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    sti
    cld
    mov [drive], dl
    in al, 0x92
    or al, 2
    and al, 0xfe
    out 0x92, al

    mov di, BOOT_INFO
    mov cx, BOOT_SIZE / 2
    xor ax, ax
    rep stosw
    mov dword [BOOT_INFO], BOOT_SIZE
    mov dword [BOOT_VERSION], 3
    mov al, [drive]
    mov [BOOT_INFO + 3224], al
    mov si, index_hash
    mov di, BOOT_INFO + 3228
    mov cx, 16
    rep movsw

    xor ebx, ebx
.e820:
    mov di, BOOT_MEMORY
    mov ax, [BOOT_COUNT]
    mov cx, 24
    mul cx
    add di, ax
    mov eax, 0xe820
    mov edx, 0x534d4150
    mov ecx, 24
    int 0x15
    jc disk_error
    cmp eax, 0x534d4150
    jne disk_error
    inc dword [BOOT_COUNT]
    cmp dword [BOOT_COUNT], BOOT_MAX_MAP
    jae .map_done
    test ebx, ebx
    jnz .e820
.map_done:
    call find_rsdp
    call choose_mode

    mov eax, 0x100000
    mov edx, KERNEL_END
    call range_available
    jc disk_error
    mov [usable_limit], ebx     ; end of the RAM region containing the kernel
    mov eax, [boot_image_lba]
    inc eax
    mov [lba], eax
    mov dword [destination], 0x100000
    mov word [remaining], KERNEL_SECTORS
    call load_sectors

    mov si, dap
    mov word [si + 2], 1
    mov dword [si + 8], 0
    mov eax, [lba]
    mov [si + 8], eax
    mov ax, BOUNCE_SEGMENT
    mov [si + 6], ax
    xor ax, ax
    mov [si + 4], ax
    call read_disk

    cmp word [selection], 0
    jne .enter
    call choose_display
.enter:
    cli
    cld
    lgdt [gdt_pointer]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:protected_entry

load_sectors:
    cmp word [remaining], 0
    je .done
.next:
    mov ax, [remaining]
    cmp ax, 16
    jbe .count_ready
    mov ax, 16
.count_ready:
    mov [read_count], ax
    mov [dap + 2], ax
    mov dword [dap + 8], 0
    mov eax, [lba]
    mov [dap + 8], eax
    mov word [dap + 4], 0
    mov word [dap + 6], BOUNCE_SEGMENT
    call read_disk

    ; FS retains a flat 4 GiB limit when returning to real mode.
    cli
    lgdt [gdt_pointer]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    mov ax, 0x10
    mov fs, ax
    mov eax, cr0
    and eax, 0xfffffffe
    mov cr0, eax
    sti

    mov ax, BOUNCE_SEGMENT
    mov ds, ax
    xor si, si
    mov edi, [cs:destination]
    movzx ecx, word [cs:read_count]
    shl ecx, 11
.copy:
    mov al, [si]
    mov [fs:edi], al
    inc si
    inc edi
    dec ecx
    jnz .copy
    xor ax, ax
    mov ds, ax
    mov [destination], edi
    movzx eax, word [read_count]
    add [lba], eax
    sub [remaining], ax
    jnz .next
.done:
    ret

; CF is clear only when a single usable E820 region contains [EAX, EDX).
range_available:
    mov ecx, [BOOT_COUNT]
    mov esi, BOOT_MEMORY
.entry:
    cmp dword [esi + 16], 1
    jne .next
    cmp dword [esi + 4], 0
    jne .next
    cmp dword [esi + 12], 0
    jne .next
    cmp eax, [esi]
    jb .next
    mov ebx, [esi]
    add ebx, [esi + 8]
    jc .next
    cmp edx, ebx
    ja .next
    clc
    ret
.next:
    add esi, 24
    loop .entry
    stc
    ret

read_disk:
    mov cx, 3
.retry:
    mov ah, 0x42
    mov dl, [drive]
    mov si, dap
    int 0x13
    jnc .ok
    push cx
    xor ah, ah
    mov dl, [drive]
    int 0x13
    pop cx
    loop .retry
    jmp disk_error
.ok:
    ret

choose_mode:
    ; Only the test kernel has a self-test entry between desktop and TTY.
%define TEXT_SELECTION (1 + HAS_SELFTEST)
    mov ax, 3                   ; 80x25 text, page 0
    int 0x10
    mov si, message
    call print
    call show_selection
    mov eax, [0x46c]
    add eax, MENU_TICKS
    mov [deadline], eax
.wait:
    mov ah, 1
    int 0x16
    jnz .key
    mov eax, [0x46c]
    cmp eax, [deadline]
    jb .wait
    jmp .selected
.key:
    xor ah, ah
    int 0x16
    cmp ah, 1                  ; Esc holds the menu even at timeout zero
    jne .navigate
    mov dword [deadline], -1
    jmp .wait
.navigate:
    cmp ah, 0x50
    jne .not_down
    cmp word [selection], TEXT_SELECTION
    jae .wait
    inc word [selection]
    call show_selection
    jmp .wait
.not_down:
    cmp ah, 0x48
    jne .not_up
    cmp word [selection], 0
    je .wait
    dec word [selection]
    call show_selection
    jmp .wait
.not_up:
    cmp ah, 0x3c                ; F2-F4: XRGB8888, F5-F7: RGB565
    jb .not_vbe
    cmp ah, 0x41
    ja .not_vbe
    sub ah, 0x3c
    mov byte [want_vbe], 32
    cmp ah, 3
    jb .resolution
    sub ah, 3
    mov byte [want_vbe], 16
.resolution:
    movzx bx, ah
    shl bx, 2
    mov eax, [resolutions + bx]
    mov [requested], eax
    mov word [selection], 0
    jmp .selected
.not_vbe:
    cmp ah, 0x1c
    jne .wait
.selected:
    mov di, BOOT_CMDLINE
%if HAS_SELFTEST
    cmp word [selection], 1
    jne .not_selftest
    mov si, selftest_command
    mov cx, 9
    rep movsb
.not_selftest:
%endif
    cmp word [selection], TEXT_SELECTION
    mov si, desktop_command
    jne .copy_command
    mov si, text_command
.copy_command:
.copy_string:
    lodsb
    stosb
    test al, al
    jnz .copy_string
.done:
    ret

choose_display:
    cmp byte [want_vbe], 0
    je .auto
    call setup_vbe
    cmp dword [BOOT_FB], 0
    jne .done
.auto:
    ; Only defer to DISPI for known VGA adapters. VMware can respond to
    ; those same ports but uses an I/O BAR, not a framebuffer, at BAR0.
    mov ax, 0xb103             ; PCI BIOS: first VGA controller
    mov ecx, 0x030000
    xor si, si
    stc
    int 0x1a
    jc .firmware
    mov ax, 0xb10a             ; read vendor and device ID
    xor di, di
    int 0x1a
    jc .firmware
    cmp ecx, 0x11111234        ; Bochs / QEMU standard VGA
    je .done
    cmp ecx, 0xbeef80ee        ; VirtualBox VGA
    je .done
.firmware:
    mov si, resolutions + 8
    cmp dword [usable_limit], 0xb00000
    jae .try
    sub si, 4
    cmp dword [usable_limit], 0x700000
    jae .try
    sub si, 4
.try:
    mov eax, [si]
    mov [requested], eax
    mov byte [want_vbe], 32
.depth:
    push si
    call setup_vbe
    pop si
    cmp dword [BOOT_FB], 0
    jne .done
    shr byte [want_vbe], 1
    cmp byte [want_vbe], 16
    je .depth
    sub si, 4
    cmp si, resolutions
    jae .try
    mov ax, 3
    int 0x10
.done:
    ret

; VBE 2+ supplies a far pointer to mode numbers, not fixed mode IDs.
; Keep the controller block intact: BIOS may store the list inside it.
setup_vbe:
    xor ax, ax
    mov es, ax
    mov di, VBE_CONTROLLER
    mov dword [di], 'VBE2'
    mov ax, 0x4f00
    int 0x10
    cmp ax, 0x004f
    jne .done
    cmp dword [VBE_CONTROLLER], 'VESA'
    jne .done
    cmp word [VBE_CONTROLLER + 4], 0x0200
    jb .done
    lgs si, [VBE_CONTROLLER + 14]
    mov bp, 256
.next:
    mov cx, [gs:si]
    add si, 2
    cmp cx, 0xffff
    je .done
    push gs
    push bp
    push si
    push cx
    mov di, VBE_MODE
    mov ax, 0x4f01
    int 0x10
    pop bx
    pop si
    pop bp
    pop gs
    mov di, VBE_MODE
    cmp ax, 0x004f
    jne .skip
    mov ax, [di]
    and al, 0x99                ; supported, color, graphics, linear
    cmp al, 0x99
    jne .skip
    mov eax, [requested]
    cmp [di + 18], eax
    jne .skip
    mov al, [want_vbe]
    cmp [di + 25], al
    jne .skip
    cmp byte [di + 27], 6       ; direct color
    jne .skip
    cmp dword [di + 40], 0
    je .skip
    mov ax, [di + 16]
    add di, 31
    cmp word [VBE_CONTROLLER + 4], 0x0300
    jb .format
    mov ax, [VBE_MODE + 50]     ; VBE 3 has separate linear fields
    mov di, VBE_MODE + 54
.format:
    mov dx, [requested]
    shl dx, 1
    cmp byte [want_vbe], 16
    je .rgb565
    shl dx, 1
    cmp ax, dx
    jb .skip
    test al, 3
    jnz .skip
    cmp dword [di], 0x08081008  ; red:8@16, green:8@8
    jne .skip
    cmp word [di + 4], 0x0008   ; blue:8@0
    jne .skip
    mov dword [BOOT_FB + 20], 0x00081020
    jmp .set
.rgb565:
    cmp ax, dx
    jb .skip
    test al, 1
    jnz .skip
    cmp dword [di], 0x05060b05  ; red:5@11, green:6@5
    jne .skip
    cmp word [di + 4], 0x0005   ; blue:5@0
    jne .skip
    mov dword [BOOT_FB + 20], 0x00050b10
    jmp .set
.skip:
    dec bp
    jnz .next
.done:
    ret
.set:
    mov [BOOT_FB + 16], ax
    or bx, 0x4000
    mov ax, 0x4f02
    int 0x10
    cmp ax, 0x004f
    jne .done
    mov eax, [VBE_MODE + 40]
    mov [BOOT_FB], eax
    mov eax, [requested]
    mov [BOOT_FB + 8], ax
    shr eax, 16
    mov [BOOT_FB + 12], ax
    ret

show_selection:
    ; BIOS write-string leaves the cursor below the help text. Repaint
    ; only the menu rows, so navigation never scrolls the screen.
    mov bp, modes
    mov dx, 0x0304              ; row 3, column 4
    xor si, si
.row:
    mov bx, 0x0007
    cmp [selection], si
    jne .draw
    mov bl, 0x1f
.draw:
    mov ax, 0x1300
    mov cx, MODE_WIDTH
    int 0x10
    add bp, MODE_WIDTH
    inc dh
    inc si
    cmp si, TEXT_SELECTION
    jbe .row
    ret

find_rsdp:
    ; ACPI 1.0 RSDP may reside in the EBDA or BIOS ROM area.
    mov ax, [0x40e]
    mov es, ax
    xor bx, bx
    mov cx, 64
    call scan_rsdp
    jc .found
    mov ax, 0xe000
    mov es, ax
    xor bx, bx
    mov cx, 8192
    call scan_rsdp
.found:
    xor ax, ax
    mov es, ax
    ret

scan_rsdp:
    mov eax, [es:bx]
    cmp eax, 0x20445352    ; "RSD "
    jne .next
    cmp dword [es:bx + 4], 0x20525450 ; "PTR "
    jne .next
    mov ax, es
    movzx eax, ax
    shl eax, 4
    add eax, ebx
    mov [BOOT_RSDP], eax
    stc
    ret
.next:
    add bx, 16
    jnc .no_wrap
    mov ax, es
    add ax, 0x1000
    mov es, ax
.no_wrap:
    loop scan_rsdp
    clc
    ret

print:
    lodsb
    test al, al
    jz .done
    mov ah, 0x0e
    xor bx, bx
    int 0x10
    jmp print
.done:
    ret

disk_error:
    mov si, error_message
    call print
.halt:
    cli
    hlt
    jmp .halt

align 4
gdt:
    dq 0
    dq 0x00cf9a000000ffff
    dq 0x00cf92000000ffff
gdt_pointer:
    dw gdt_pointer - gdt - 1
    dd gdt

align 4
dap:
    db 16, 0
    dw 0
    dw 0
    dw BOUNCE_SEGMENT
    dq 0
destination: dd 0
lba: dd 0
deadline: dd 0
usable_limit: dd 0
drive: db 0
selection: dw 0
want_vbe: db 0
requested: dd 0
resolutions: dw 640, 480, 800, 600, 1024, 768
read_count: dw 0
remaining: dw 0
message: db 13, 10, '    Ciel   /   Boot menu'
         times 5 + HAS_SELFTEST db 13, 10
         db '    Up/Down  Select    Enter  Start    Esc  Stop timer', 13, 10, 13, 10
         db '    Display    640x480    800x600    1024x768', 13, 10
         db '    32-bit        F2         F3          F4', 13, 10
         db '    16-bit        F5         F6          F7', 13, 10, 0
modes:   db '  Desktop             '
MODE_WIDTH equ $ - modes
%if HAS_SELFTEST
         db '  Kernel self-test    '
%endif
         db '  Text console        '
%if HAS_SELFTEST
selftest_command: db 'selftest '
%endif
error_message: db 13, 10, 'Ciel: BIOS disk or memory error.', 13, 10, 0
text_command: db 'ciel.mode=text '
desktop_command: db ROOT_CMD, 0
index_hash: db INDEX_HASH

bits 32
protected_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov esp, 0x90000
    mov edi, BSS_START
    mov ecx, BSS_END - BSS_START
    xor eax, eax
    rep stosb
    mov eax, CIEL_MAGIC
    mov ebx, BOOT_INFO
    mov edx, KERNEL_ENTRY
    jmp edx

    times 2048-($-$$) db 0
