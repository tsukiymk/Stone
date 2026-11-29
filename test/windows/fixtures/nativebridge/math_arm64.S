.text
.p2align 2
.global Java_com_trebledot_stone_nativebridge_MainActivity_nativeMath
.type Java_com_trebledot_stone_nativebridge_MainActivity_nativeMath,%function
Java_com_trebledot_stone_nativebridge_MainActivity_nativeMath:
    stp x29, x30, [sp, #-128]!
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    adrp x0, bridge_math_name
    add x0, x0, :lo12:bridge_math_name
    mov w1, #2
    bl dlopen
    mov w24, #0
    cbz x0, .Lmath_return
    mov x19, x0
    mov w24, #-1
    adrp x1, floor_name
    add x1, x1, :lo12:floor_name
    bl dlsym
    cbz x0, .Lmath_close
    mov x20, x0
    mov x0, x19
    adrp x1, sincos_name
    add x1, x1, :lo12:sincos_name
    bl dlsym
    cbz x0, .Lmath_close
    mov x21, x0
    adrp x8, floor_input
    add x8, x8, :lo12:floor_input
    ldr q0, [x8]
    blr x20
    umov x8, v0.d[0]
    cbnz x8, .Lmath_close
    umov x8, v0.d[1]
    mov x9, #0xc000000000000000
    cmp x8, x9
    b.ne .Lmath_close
    adrp x8, sincos_input
    add x8, x8, :lo12:sincos_input
    ldr q0, [x8]
    add x0, sp, #80
    add x1, sp, #96
    blr x21
    ldp x8, x9, [sp, #80]
    cbnz x8, .Lmath_close
    mov x10, #0x3f87000000000000
    cmp x9, x10
    b.ne .Lmath_close
    ldp x8, x9, [sp, #96]
    cbnz x8, .Lmath_close
    mov x10, #0x3fff000000000000
    cmp x9, x10
    b.ne .Lmath_close
    mov w24, #1
.Lmath_close:
    mov x0, x19
    bl dlclose
.Lmath_return:
    mov w0, w24
    ldp x23, x24, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #128
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_nativeMath, .-Java_com_trebledot_stone_nativebridge_MainActivity_nativeMath

.section .rodata
bridge_math_name: .asciz "/stone/native-bridge/arm64/libm.so"
floor_name: .asciz "floorl"
sincos_name: .asciz "sincosl"
.p2align 4
// -(1 + 2^-112) must floor to -2; narrowing to double would produce -1.
floor_input: .quad 1, 0xbfff000000000000
// sin(2^-120) rounds to 2^-120 and cos(2^-120) rounds to 1 in binary128.
sincos_input: .quad 0, 0x3f87000000000000
.section .note.GNU-stack,"",%progbits
