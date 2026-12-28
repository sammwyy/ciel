/* Entry stack: argc, argv[0..argc-1], NULL. */
.section .text
.global _start
.type _start, @function
_start:
    movl (%esp), %eax
    leal 4(%esp), %ebx
    andl $-16, %esp
    subl $8, %esp
    pushl %ebx
    pushl %eax
    call __libc_start
    ud2
.size _start, . - _start
