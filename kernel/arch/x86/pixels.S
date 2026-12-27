/* Only called after arch_pixel_simd(). Preserve the live owner's full
 * register, including during a syscall. Do not vzeroupper: the caller
 * can own every other YMM register. */
    .text
    .globl arch_copy_pixels
arch_copy_pixels:
    mov 4(%esp), %edx
    mov 8(%esp), %eax
    mov 12(%esp), %ecx
    cmpb $0, arch_avx2
    je .Lcopy_sse
    sub $32, %esp
    vmovdqu %ymm0, (%esp)
    cmp $16, %ecx
    jb .Lcopy_restore
.Lcopy_avx:
    .irp off,0,32
    vmovdqu \off(%eax), %ymm0
    vmovdqu %ymm0, \off(%edx)
    .endr
    add $64, %eax
    add $64, %edx
    sub $16, %ecx
    cmp $16, %ecx
    jae .Lcopy_avx
.Lcopy_restore:
    vmovdqu (%esp), %ymm0
    add $32, %esp
    jmp .Lcopy_tail
.Lcopy_sse:
    sub $16, %esp
    movdqu %xmm0, (%esp)
    cmp $16, %ecx
    jb 2f
1:
    .irp off,0,16,32,48
    movdqu \off(%eax), %xmm0
    movdqu %xmm0, \off(%edx)
    .endr
    add $64, %eax
    add $64, %edx
    sub $16, %ecx
    cmp $16, %ecx
    jae 1b
2:
    movdqu (%esp), %xmm0
    add $16, %esp
.Lcopy_tail:
    test %ecx, %ecx
    jz 4f
3:
    pushl (%eax)
    popl (%edx)
    add $4, %eax
    add $4, %edx
    dec %ecx
    jnz 3b
4:
    ret

    .globl arch_fill_pixels
arch_fill_pixels:
    mov 4(%esp), %edx
    mov 8(%esp), %eax
    mov 12(%esp), %ecx
    cmpb $0, arch_avx2
    je .Lfill_sse
    sub $32, %esp
    vmovdqu %ymm0, (%esp)
    vpbroadcastd 40(%esp), %ymm0
    cmp $16, %ecx
    jb .Lfill_restore
.Lfill_avx:
    vmovdqu %ymm0, (%edx)
    vmovdqu %ymm0, 32(%edx)
    add $64, %edx
    sub $16, %ecx
    cmp $16, %ecx
    jae .Lfill_avx
.Lfill_restore:
    vmovdqu (%esp), %ymm0
    add $32, %esp
    jmp .Lfill_tail
.Lfill_sse:
    sub $16, %esp
    movdqu %xmm0, (%esp)
    movd %eax, %xmm0
    pshufd $0, %xmm0, %xmm0
    cmp $16, %ecx
    jb 2f
1:
    .irp off,0,16,32,48
    movdqu %xmm0, \off(%edx)
    .endr
    add $64, %edx
    sub $16, %ecx
    cmp $16, %ecx
    jae 1b
2:
    movdqu (%esp), %xmm0
    add $16, %esp
.Lfill_tail:
    test %ecx, %ecx
    jz 4f
3:
    mov %eax, (%edx)
    add $4, %edx
    dec %ecx
    jnz 3b
4:
    ret

    .section .note.GNU-stack,"",@progbits
