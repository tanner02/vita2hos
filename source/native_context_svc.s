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

.global v2h_native_get_thread_core_mask
.type v2h_native_get_thread_core_mask, %function
/* svcGetThreadCoreMask's AArch32 ABI is r0=preferred output pointer,
 * r1=affinity output pointer, r2=handle; r0 returns Result and r1/r2-r3
 * return the preferred core and 64-bit affinity mask. Preserve outputs on
 * failure and keep SP 8-byte aligned across SVC. */
v2h_native_get_thread_core_mask:
    push {r4-r6, lr}
    mov r4, r0
    mov r5, r1
    svc #0x0e
    cmp r0, #0
    bne 1f
    str r1, [r4]
    str r2, [r5]
    str r3, [r5, #4]
1:
    pop {r4-r6, pc}
.size v2h_native_get_thread_core_mask, .-v2h_native_get_thread_core_mask

.global v2h_native_set_thread_core_mask
.type v2h_native_set_thread_core_mask, %function
/* svcSetThreadCoreMask AArch32 ABI: r0=handle, r1=preferred core,
 * r2/r3=low/high affinity mask. Preserve the full 64-bit mask. */
v2h_native_set_thread_core_mask:
    push {r4, lr}
    svc #0x0f
    pop {r4, pc}
.size v2h_native_set_thread_core_mask, .-v2h_native_set_thread_core_mask
.section .note.GNU-stack,"",%progbits
