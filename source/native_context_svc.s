.syntax unified
.arm
.text
.align 2
.global v2h_get_native_thread_context
.type v2h_get_native_thread_context, %function
/* AArch32 SVC ABI: r0 = 0x320-byte output buffer, r1 = thread handle;
 * r0 returns Result. libnx32 declares this call but does not provide its stub. */
v2h_get_native_thread_context:
    svc #0x33
    bx lr
.size v2h_get_native_thread_context, .-v2h_get_native_thread_context
.section .note.GNU-stack,"",%progbits
