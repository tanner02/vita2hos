.syntax unified
.arm
.fpu neon
.text
.align 2
.global v2h_native_fpscr
.type v2h_native_fpscr, %function
v2h_native_fpscr:
    vmrs r0, fpscr
    bx lr
.size v2h_native_fpscr, .-v2h_native_fpscr
.section .note.GNU-stack,"",%progbits
