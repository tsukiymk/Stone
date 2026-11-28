.text
.p2align 2
.global Java_com_trebledot_stone_nativebridge_MainActivity_lockBitmap
.type Java_com_trebledot_stone_nativebridge_MainActivity_lockBitmap,%function
Java_com_trebledot_stone_nativebridge_MainActivity_lockBitmap:
    stp x29, x30, [sp, #-16]!
    stp x19, x20, [sp, #-16]!
    sub sp, sp, #32
    mov x19, x0
    mov x20, x2
    mov x1, x20
    mov x2, sp
    bl AndroidBitmap_getInfo
    cbnz w0, 1f
    ldr w8, [sp]
    cmp w8, #2
    b.ne 1f
    ldr w8, [sp, #4]
    cmp w8, #2
    b.ne 1f
    ldr w8, [sp, #12]
    cmp w8, #1
    b.ne 1f
    mov x0, x19
    mov x1, x20
    add x2, sp, #24
    bl AndroidBitmap_lockPixels
    cbnz w0, 1f
    ldr x0, [sp, #24]
    b 2f
1:  mov x0, #0
2:  add sp, sp, #32
    ldp x19, x20, [sp], #16
    ldp x29, x30, [sp], #16
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_lockBitmap, .-Java_com_trebledot_stone_nativebridge_MainActivity_lockBitmap

.global Java_com_trebledot_stone_nativebridge_MainActivity_unlockBitmap
.type Java_com_trebledot_stone_nativebridge_MainActivity_unlockBitmap,%function
Java_com_trebledot_stone_nativebridge_MainActivity_unlockBitmap:
    stp x29, x30, [sp, #-16]!
    ldr w8, [x3]
    mov w9, #0xffff0000
    cmp w8, w9
    b.ne 1f
    mov w8, #0x5634
    movk w8, #0xff78, lsl #16
    str w8, [x3]
    mov x1, x2
    bl AndroidBitmap_unlockPixels
    cbnz w0, 1f
    mov w0, #42
    b 2f
1:  mov w0, #0
2:  ldp x29, x30, [sp], #16
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_unlockBitmap, .-Java_com_trebledot_stone_nativebridge_MainActivity_unlockBitmap

.global Java_com_trebledot_stone_nativebridge_MainActivity_unlockAgain
.type Java_com_trebledot_stone_nativebridge_MainActivity_unlockAgain,%function
Java_com_trebledot_stone_nativebridge_MainActivity_unlockAgain:
    mov x1, x2
    b AndroidBitmap_unlockPixels
.size Java_com_trebledot_stone_nativebridge_MainActivity_unlockAgain, .-Java_com_trebledot_stone_nativebridge_MainActivity_unlockAgain
.section .note.GNU-stack,"",%progbits
