/* The original stack holds argv and libc's process lifetime record. */
.text
.global win_stack_call
.type win_stack_call, @function
win_stack_call:
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl %esp, %edx
    movl 20(%edx), %esp
    subl $16, %esp
    movl %edx, (%esp)
    call *24(%edx)
    cld
    movl (%esp), %esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    ret
.size win_stack_call, . - win_stack_call
.section .note.GNU-stack,"",@progbits
