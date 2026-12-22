// aps5_host_bridge(GuestState* state, uint64_t target): calls a host (AAPCS64) function with the
// guest's SysV argument registers. rdi, rsi, rdx, rcx, r8, r9 become x0-x5, the guest stack
// arguments 7 and 8 become x6 and x7, and xmm0-7 become q0-q7. x0/x1 return into rax/rdx and
// q0/q1 into xmm0/xmm1. The guest return address is at [rsp], so stack arguments start at rsp + 8.
    .text
    .p2align 2
    .globl _aps5_host_bridge
_aps5_host_bridge:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    .cfi_def_cfa w29, 32
    .cfi_offset w30, -24
    .cfi_offset w29, -32
    stp x19, x20, [sp, #16]
    .cfi_offset w20, -8
    .cfi_offset w19, -16
    mov x19, x0
    mov x16, x1
    add x9, x19, #160
    ldr q0, [x9, #0]
    ldr q1, [x9, #32]
    ldr q2, [x9, #64]
    ldr q3, [x9, #96]
    ldr q4, [x9, #128]
    ldr q5, [x9, #160]
    ldr q6, [x9, #192]
    ldr q7, [x9, #224]
    ldr x10, [x19, #32]
    ldr x6, [x10, #8]
    ldr x7, [x10, #16]
    ldr x0, [x19, #56]
    ldr x1, [x19, #48]
    ldr x2, [x19, #16]
    ldr x3, [x19, #8]
    ldr x4, [x19, #64]
    ldr x5, [x19, #72]
    blr x16
    str x0, [x19, #0]
    str x1, [x19, #16]
    add x9, x19, #160
    str q0, [x9, #0]
    str q1, [x9, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc

// aps5_host_bridge_stack(GuestState* state, uint64_t target, const void* stack, uint64_t bytes): the
// same with bytes (a multiple of 16) of already packed AAPCS64 stack arguments copied below sp.
    .p2align 2
    .globl _aps5_host_bridge_stack
_aps5_host_bridge_stack:
    .cfi_startproc
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    .cfi_def_cfa w29, 48
    .cfi_offset w30, -40
    .cfi_offset w29, -48
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    .cfi_offset w20, -24
    .cfi_offset w19, -32
    .cfi_offset w22, -8
    .cfi_offset w21, -16
    mov x19, x0
    mov x16, x1
    mov x21, x3
    sub sp, sp, x21
    mov x9, #0
1:
    cmp x9, x21
    b.hs 2f
    add x13, x2, x9
    ldp x10, x11, [x13]
    add x12, sp, x9
    stp x10, x11, [x12]
    add x9, x9, #16
    b 1b
2:
    add x9, x19, #160
    ldr q0, [x9, #0]
    ldr q1, [x9, #32]
    ldr q2, [x9, #64]
    ldr q3, [x9, #96]
    ldr q4, [x9, #128]
    ldr q5, [x9, #160]
    ldr q6, [x9, #192]
    ldr q7, [x9, #224]
    ldr x10, [x19, #32]
    ldr x6, [x10, #8]
    ldr x7, [x10, #16]
    ldr x0, [x19, #56]
    ldr x1, [x19, #48]
    ldr x2, [x19, #16]
    ldr x3, [x19, #8]
    ldr x4, [x19, #64]
    ldr x5, [x19, #72]
    blr x16
    add sp, sp, x21
    str x0, [x19, #0]
    str x1, [x19, #16]
    add x9, x19, #160
    str q0, [x9, #0]
    str q1, [x9, #32]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret
    .cfi_endproc

    .p2align 2
    .globl _aps5_host_bridge_result
_aps5_host_bridge_result:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    .cfi_def_cfa w29, 32
    .cfi_offset w30, -24
    .cfi_offset w29, -32
    stp x19, x20, [sp, #16]
    .cfi_offset w20, -8
    .cfi_offset w19, -16
    mov x19, x0
    mov x16, x1
    add x9, x19, #160
    ldr q0, [x9, #0]
    ldr q1, [x9, #32]
    ldr q2, [x9, #64]
    ldr q3, [x9, #96]
    ldr q4, [x9, #128]
    ldr q5, [x9, #160]
    ldr q6, [x9, #192]
    ldr q7, [x9, #224]
    ldr x10, [x19, #32]
    ldr x5, [x10, #8]
    ldr x6, [x10, #16]
    ldr x7, [x10, #24]
    ldr x20, [x19, #56]
    mov x8, x20
    ldr x0, [x19, #48]
    ldr x1, [x19, #16]
    ldr x2, [x19, #8]
    ldr x3, [x19, #64]
    ldr x4, [x19, #72]
    blr x16
    str x20, [x19, #0]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc

    .p2align 2
    .globl _aps5_host_call_frame
_aps5_host_call_frame:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    .cfi_def_cfa w29, 32
    .cfi_offset w30, -24
    .cfi_offset w29, -32
    stp x19, x20, [sp, #16]
    .cfi_offset w20, -8
    .cfi_offset w19, -16
    mov x19, x0
    mov x16, x1
    ldr x9, [x19, #208]
    sub sp, sp, x9
    add x10, x19, #224
    mov x11, sp
1:
    cbz x9, 2f
    ldr x12, [x10], #8
    str x12, [x11], #8
    sub x9, x9, #8
    b 1b
2:
    ldp q0, q1, [x19, #80]
    ldp q2, q3, [x19, #112]
    ldp q4, q5, [x19, #144]
    ldp q6, q7, [x19, #176]
    ldp x0, x1, [x19, #0]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldp x6, x7, [x19, #48]
    ldr x8, [x19, #64]
    blr x16
    stp x0, x1, [x19, #0]
    stp q0, q1, [x19, #80]
    stp q2, q3, [x19, #112]
    mov sp, x29
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc

// aps5_enter: a host (AAPCS64) call of a guest function, reached through the fault redirect with the
// translated function in x16. Saves x0-x7 and q0-q7, runs aps5_enter_guest(frame, x16) and returns
// its x0/x1 and q0/q1 to the host caller, whose return address is still in x30.
    .p2align 2
    .globl _aps5_enter
_aps5_enter:
    .cfi_startproc
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    .cfi_def_cfa w29, 16
    .cfi_offset w30, -8
    .cfi_offset w29, -16
    sub sp, sp, #192
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp q0, q1, [sp, #64]
    stp q2, q3, [sp, #96]
    stp q4, q5, [sp, #128]
    stp q6, q7, [sp, #160]
    mov x0, sp
    mov x1, x16
    bl _aps5_enter_guest
    ldp x0, x1, [sp, #0]
    ldp q0, q1, [sp, #64]
    add sp, sp, #192
    ldp x29, x30, [sp], #16
    ret
    .cfi_endproc
