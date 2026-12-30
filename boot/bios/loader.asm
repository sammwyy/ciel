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
%define PREFERRED       (BOOT_INFO + 3284)
%define SUGGESTED       (BOOT_INFO + 3288)
%define MODE_COUNT      (BOOT_INFO + 3292)
%define MODE_LIST       (BOOT_INFO + 3296)
%define MAX_MODES       128
%define BOOT_APM        (MODE_LIST + MAX_MODES * 6)
%define BOOT_PNP        (BOOT_APM + 18)
%if HANDOFF = 7
%define BOOT_SIZE       (BOOT_PNP + 2 - BOOT_INFO)
%elif HANDOFF = 6
%define BOOT_SIZE       (BOOT_APM + 18 - BOOT_INFO)
%elif HANDOFF = 5
%define BOOT_SIZE       (BOOT_APM - BOOT_INFO)
%else
%error unsupported kernel handoff
%endif
%define VBE_CONTROLLER  0x6000
%define VBE_MODE        0x6200
%define EDID            0x6300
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
disk_lba: dd 0                  ; nonzero only on entry from mbr.asm
profile: times 32 db 0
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
    mov dword [BOOT_VERSION], HANDOFF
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
    add eax, LOADER_SECTORS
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

%if HANDOFF = 7
    call find_pnp
%endif
    call choose_display
%if HAS_APM && HANDOFF >= 6
    call find_apm
%endif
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

    ; A BIOS IRQ can reload selector 10h as a real-mode segment and
    ; move the destination by 100h. Keep interrupts masked until ES is
    ; ordinary again. Each copy is at most 16 sectors (32 KiB).
    cli
    lgdt [gdt_pointer]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    mov ax, 0x10
    mov es, ax
    mov eax, cr0
    and eax, 0xfffffffe
    mov cr0, eax
    mov ax, BOUNCE_SEGMENT
    mov ds, ax
    xor esi, esi
    mov edi, [cs:destination]
    movzx ecx, word [cs:read_count]
    shl ecx, 9                  ; 512 dwords per optical sector
    cld
    a32 rep movsd
    xor ax, ax
    mov ds, ax
    mov es, ax
    sti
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
    cmp dword [disk_lba], 0
    je .optical
    mov eax, [dap + 8]
    sub eax, [boot_image_lba]
    shl eax, 2
    add eax, [disk_lba]
    mov [dap + 8], eax
    shl word [dap + 2], 2
.optical:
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
    cmp byte [profile], 0
    je .copy_string
    ; Preserve the menu prefix and Live build ID, not any data selector
    ; that belonged to the source CD.
    mov cx, desktop_command - text_command
    cmp si, text_command
    jne .installed
    rep movsb
.installed:
    mov si, disk_command
    mov cx, disk_id - disk_command
    rep movsb
    mov si, desktop_command + 10
    mov cx, 32
    rep movsb
    mov si, data_command
    mov cx, data_end - data_command
    rep movsb
    mov si, profile
    mov cx, 32
    rep movsb
    ret
.copy_string:
    lodsb
    stosb
    test al, al
    jnz .copy_string
.done:
    ret

choose_display:
    ; The software compositor always needs four RAM bytes per pixel.
    ; Spend at most one third of contiguous post-kernel RAM, and reserve
    ; 1 MiB for driver/heap startup plus 3 MiB for the desktop and apps.
    mov eax, [usable_limit]
    sub eax, KERNEL_END
    cmp eax, 0x400000
    jbe .done
    mov ebx, eax
    sub ebx, 0x400000
    xor edx, edx
    mov ecx, 3
    div ecx
    cmp eax, ebx
    jbe .budget
    mov eax, ebx
.budget:
    shr eax, 2
    mov [max_pixels], eax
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
    je .native
    cmp ecx, 0xbeef80ee        ; VirtualBox VGA
    je .windowed
    cmp ecx, 0x10501af4        ; VirtIO VGA has a DISPI fallback at BAR0
    jne .not_dispi
.windowed:
    ; Start windowed, not at the largest size that fits virtual VRAM.
    mov dword [max_width], 1280
    mov dword [max_height], 800
    jmp .native
.not_dispi:
    cmp cx, 0x15ad
    jne .firmware
    mov byte [vmware], 1
    ; Some SVGA II firmware lists VBE sizes the runtime registers cannot
    ; restore. Read the native bounds without changing the current mode.
    cmp ecx, 0x040515ad
    jne .firmware
    mov ax, 0xb10a
    mov di, 0x10                ; BAR0: SVGA II index/value ports
    int 0x1a
    jc .firmware
    test cl, 1
    jz .firmware
    and ecx, 0xfffffffc
    jz .firmware
    cmp ecx, 0xfff0
    ja .firmware
    mov dx, cx
    mov eax, 4                  ; SVGA_REG_MAX_WIDTH
    out dx, eax
    inc dx
    in eax, dx
    cmp eax, 640
    jb .firmware
    mov [max_width], eax
    dec dx
    mov eax, 5                  ; SVGA_REG_MAX_HEIGHT
    out dx, eax
    inc dx
    in eax, dx
    cmp eax, 480
    jb .firmware
    mov [max_height], eax
    jmp .firmware
.native:
    mov byte [dispi], 1
.firmware:
    cmp word [selection], 0
    je .monitor
    cmp byte [dispi], 0         ; text -> desktop can use DISPI later
    je .done
.monitor:
    call read_monitor
    call setup_vbe
.done:
    ret

; DDC block zero, first preferred detailed timing. Ignore corrupt,
; interlaced or non-timing descriptors rather than treating them as limits.
read_monitor:
    xor ax, ax
    mov es, ax
    mov di, EDID
    mov ax, 0x4f15
    mov bx, 1
    xor cx, cx
    xor dx, dx
    int 0x10
    cmp ax, 0x004f
    jne .fallback
    cmp dword [EDID], 0xffffff00
    jne .fallback
    cmp dword [EDID + 4], 0x00ffffff
    jne .fallback
    mov si, EDID
    mov cx, 128
    xor al, al
.checksum:
    add al, [si]
    inc si
    loop .checksum
    test al, al
    jnz .fallback
    cmp byte [EDID + 18], 1
    jne .fallback
    test byte [EDID + 24], 2
    jz .fallback
    cmp word [EDID + 54], 0
    je .fallback
    test byte [EDID + 71], 0x80
    jnz .fallback
    mov ah, [EDID + 58]
    shr ah, 4
    mov al, [EDID + 56]
    mov dh, [EDID + 61]
    shr dh, 4
    mov dl, [EDID + 59]
    jmp .check
.fallback:
    ; Workstation may expose a virtual screen size but no DDC block.
    cmp byte [vmware], 0
    je .done
    mov eax, 0x564d5868         ; VMware GETVERSION, check protocol first
    xor ebx, ebx
    mov ecx, 10
    mov edx, 0x5658
    in eax, dx
    cmp ebx, 0x564d5868
    jne .done
    mov eax, 0x564d5868
    xor ebx, ebx
    mov ecx, 15                 ; GETSCREENSIZE: width:height
    mov edx, 0x5658
    in eax, dx
    mov dx, ax
    shr eax, 16
    cmp ax, 16384
    ja .done
    cmp dx, 16384
    ja .done
.check:
    cmp ax, 640
    jb .done
    cmp dx, 480
    jb .done
    mov [PREFERRED], ax
    mov [PREFERRED + 2], dx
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
.rank:
    mov dword [best_score], 0
    mov word [MODE_COUNT], 0
    lgs si, [VBE_CONTROLLER + 14]
    mov bp, 256
.next:
    mov cx, [gs:si]
    add si, 2
    cmp cx, 0xffff
    je .choose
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
    cmp word [di + 18], 640
    jb .skip
    cmp word [di + 20], 480
    jb .skip
    cmp word [di + 18], 4096
    ja .skip
    cmp word [di + 20], 4096
    ja .skip
    cmp byte [want_vbe], 0
    jne .validate
    cmp dword [PREFERRED], 0
    je .validate
    mov ax, [PREFERRED]
    cmp [di + 18], ax
    ja .skip
    mov ax, [PREFERRED + 2]
    cmp [di + 20], ax
    ja .skip
.validate:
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
    mov dx, [VBE_MODE + 18]
    shl dx, 1
    cmp byte [VBE_MODE + 25], 16
    je .rgb565
    cmp byte [VBE_MODE + 25], 32
    jne .skip
    shl dx, 1
    cmp ax, dx
    jb .skip
    test al, 3
    jnz .skip
    cmp dword [di], 0x08081008  ; red:8@16, green:8@8
    jne .skip
    cmp word [di + 4], 0x0008   ; blue:8@0
    jne .skip
    mov dword [format], 0x00081020
    jmp .score
.rgb565:
    cmp ax, dx
    jb .skip
    test al, 1
    jnz .skip
    cmp dword [di], 0x05060b05  ; red:5@11, green:6@5
    jne .skip
    cmp word [di + 4], 0x0005   ; blue:5@0
    jne .skip
    mov dword [format], 0x00050b10
.score:
    mov [pitch], ax
    movzx eax, ax
    movzx edx, word [VBE_MODE + 20]
    imul eax, edx
    movzx ecx, word [VBE_CONTROLLER + 18]
    shl ecx, 16                 ; reported VRAM in 64 KiB units
    jz .area
    cmp byte [vmware], 0
    je .fits
    add eax, 4096               ; Workstation ULM maps an extra page
.fits:
    cmp eax, ecx
    ja .skip
.area:
    ; Keep validated geometries, not firmware pointers, for runtime drivers.
    ; Only the boot choice is limited by the early RAM budget.
    mov di, [MODE_COUNT]
    cmp di, MAX_MODES
    jae .candidate
    imul di, di, 6
    mov eax, [VBE_MODE + 18]
    mov [MODE_LIST + di], eax
    mov al, [format]
    mov [MODE_LIST + di + 4], al
    inc word [MODE_COUNT]
.candidate:
    cmp byte [want_vbe], 0
    je .automatic
    mov eax, [requested]
    cmp [VBE_MODE + 18], eax
    jne .skip
    mov al, [want_vbe]
    cmp [format], al
    jne .skip
    jmp .budget
.automatic:
    movzx eax, word [VBE_MODE + 18]
    ; SVGA maxima describe a virtual canvas, not the host window.
    cmp byte [vmware], 0
    je .bounds
    cmp dword [PREFERRED], 0
    jne .bounds
    cmp eax, 1280
    ja .skip
    cmp edx, 800
    ja .skip
.bounds:
    cmp eax, [max_width]
    ja .skip
    cmp edx, [max_height]
    ja .skip
    cmp byte [dispi], 0
    je .budget
    cmp byte [format], 32
    jne .skip
.budget:
    movzx eax, word [VBE_MODE + 18]
    imul eax, edx
    cmp eax, [max_pixels]
    ja .skip
    shl eax, 1
    cmp byte [format], 32
    jne .aspect
    inc eax
.aspect:
    ; Without DDC, Workstation can advertise a virtual canvas larger than
    ; any host display. Prefer full-color widescreen over its 4:3 modes.
    movzx ecx, word [PREFERRED]
    movzx edi, word [PREFERRED + 2]
    test ecx, ecx
    jnz .ratio
    cmp byte [vmware], 0
    je .compare
    mov ecx, 16
    mov edi, 9
    cmp byte [format], 32
    jne .ratio
    or eax, 0x20000000
.ratio:
    ; Within ~3% of the target aspect ratio, favor the most pixels.
    ; Fall back to other shapes when no matching mode fits.
    imul ecx, edx
    movzx edx, word [VBE_MODE + 18]
    imul edx, edi
    sub edx, ecx
    jns .positive
    neg edx
.positive:
    shr ecx, 5
    cmp edx, ecx
    ja .compare
    or eax, 0x40000000
.compare:
    cmp eax, [score_limit]
    jae .skip
    cmp eax, [best_score]
    jbe .skip
    mov [best_score], eax
    mov [best_mode], bx
    mov eax, [VBE_MODE + 18]
    mov [SUGGESTED], eax
    mov eax, [VBE_MODE + 40]
    mov [best_address], eax
    mov ax, [pitch]
    mov [BOOT_FB + 16], ax
    mov eax, [format]
    mov [BOOT_FB + 20], eax
.skip:
    dec bp
    jnz .next
.choose:
    cmp dword [best_score], 0
    jne .selected
    cmp byte [want_vbe], 0
    je .done
    mov byte [want_vbe], 0
    mov dword [score_limit], -1
    jmp .rank
.done:
    ret
.selected:
    cmp byte [want_vbe], 0
    jne .set
    cmp byte [dispi], 0
    jne .done
.set:
    mov bx, [best_mode]
    or bx, 0x4000
    mov ax, 0x4f02
    int 0x10
    cmp ax, 0x004f
    je .publish
    mov eax, [best_score]       ; never retry an already rejected mode
    mov [score_limit], eax
    jmp .rank
.publish:
    mov eax, [best_address]
    mov [BOOT_FB], eax
    mov eax, [SUGGESTED]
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

%if HANDOFF = 7
; PnP BIOS 1.0a 4.4-4.5.2. Read only current assignments. The AP
; trampoline is still at 10000h; keep the snapshot in separate low RAM.
%ifdef PNP_FIXTURE
%define PNP_ROM 0x8a0
%else
%define PNP_ROM 0xf000
%endif
find_pnp:
    push es
    mov ax, PNP_ROM
    mov es, ax
    xor bx, bx
.scan:
    cmp dword [es:bx], '$PnP'
    jne .next
    cmp word [es:bx + 4], 0x2110
    jne .next
    mov si, bx
    mov cx, 33
    xor al, al
.checksum:
    add al, [es:si]
    inc si
    loop .checksum
    test al, al
    jnz .next
    movzx eax, word [es:bx + 15]
    shl eax, 4
    movzx edx, word [es:bx + 13]
    add eax, edx
    sub eax, PNP_ROM * 16
    cmp eax, 0xffff
    jbe .found
.next:
    add bx, 16
    cmp bx, 0xffdf
    jbe .scan
.done:
    pop es
    ret
.found:
    mov eax, [es:bx + 13]
    mov [pnp_entry], eax
    mov ax, [es:bx + 27]
    mov [pnp_data], ax
    push ax
    push ds
    push word pnp_max
    push ds
    push word pnp_count
    push word 0
    call far [pnp_entry]
    add sp, 12
    test ax, ax
    jnz .done
    cmp byte [pnp_count], 0
    je .done
    mov word [BOOT_PNP], 0xffff
    cmp word [pnp_max], 14
    jb .done
    mov eax, 0x20000
    mov edx, 0x28000
    call range_available
    jc .done
    mov ax, 0x2000
    mov es, ax
    xor di, di
.node:
    mov ax, 0x8000
    sub ax, di
    cmp ax, [pnp_max]
    jb .done
    mov word [es:di], 0
    push word [pnp_data]
    push word 1                  ; dynamic, not next boot
    push es
    push di
    push ds
    push word pnp_handle
    push word 1
    call far [pnp_entry]
    add sp, 14
    test ax, ax
    jnz .done
    mov ax, [es:di]
    cmp ax, 14
    jb .done
    cmp ax, [pnp_max]
    ja .done
    add di, ax
    dec byte [pnp_count]
    jz .last
    cmp byte [pnp_handle], 0xff
    jne .node
    jmp .done
.last:
    cmp byte [pnp_handle], 0xff
    jne .done
    mov [BOOT_PNP], di
    jmp .done
pnp_entry: dd 0
pnp_data: dw 0
pnp_max: dw 0
pnp_count: dw 0
pnp_handle: dw 0
%endif

%if HAS_APM && HANDOFF >= 6
; Intel/Microsoft APM 1.2 sections 4.6.1 and 4.6.4. Do not take
; ownership from ACPI, a prior OS connection or a disabled BIOS.
find_apm:
    cmp dword [BOOT_RSDP], 0
    jne .done
    mov ax, 0x5300
    xor bx, bx
    int 0x15
    jc .done
    cmp bx, 0x504d
    jne .done
    cmp ax, 0x0102
    jne .done
    and cx, 0x1a
    cmp cx, 2
    jne .done
    mov ax, 0x5303
    xor ebx, ebx
    xor esi, esi
    int 0x15
    jc .done
    mov [BOOT_APM + 2], ax
    mov [BOOT_APM + 4], cx
    mov [BOOT_APM + 6], dx
    mov [BOOT_APM + 8], ebx
    mov [BOOT_APM + 12], esi
    mov [BOOT_APM + 16], di
    ; Reject pointers outside firmware memory while we can still
    ; disconnect safely with a real-mode call.
    cmp ax, 0xc000
    jb .disconnect
    cmp cx, 0xc000
    jb .disconnect
    cmp dx, 0x9000
    jb .disconnect
    xor bx, bx
.segment:
    movzx eax, word [BOOT_APM + 2 + bx]
    shl eax, 4
    movzx ecx, word [BOOT_APM + 12 + bx]
    test ecx, ecx
    jz .disconnect
    add eax, ecx
    cmp eax, 0x100000
    ja .disconnect
    add bx, 2
    cmp bx, 6
    jb .segment
    movzx ecx, si
    cmp [BOOT_APM + 8], ecx
    jae .disconnect
    mov word [BOOT_APM], 0x0102
.done:
    ret
.disconnect:
    mov ax, 0x5304
    xor bx, bx
    int 0x15
    ret
%endif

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
max_pixels: dd 0
max_width: dd 4096
max_height: dd 4096
best_score: dd 0
score_limit: dd -1
best_address: dd 0
best_mode: dw 0
format: dd 0
pitch: dw 0
dispi: db 0
vmware: db 0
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
disk_command: db 'root=disk:'
disk_id:
data_command: db ' ciel.data='
data_end:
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

%ifdef PNP_FIXTURE
    times PNP_ROM * 16 - 0x7c00 - ($-$$) db 0
    incbin PNP_FIXTURE
%endif
    times LOADER_SECTORS * 2048-($-$$) db 0
