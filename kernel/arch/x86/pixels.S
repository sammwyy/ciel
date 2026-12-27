/* Only called after arch_pixel_simd(). Preserve the live owner's XMM0,
 * including during a syscall. Never touch bytes beyond a clipped row. */
    .text
    .globl arch_copy_pixels
arch_copy_pixels:
    mov 4(%esp), %edx
    mov 8(%esp), %eax
    mov 12(%esp), %ecx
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
