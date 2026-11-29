.text
.p2align 2
.global Java_com_trebledot_stone_nativebridge_MainActivity_nativeAsset
.type Java_com_trebledot_stone_nativebridge_MainActivity_nativeAsset,%function
Java_com_trebledot_stone_nativebridge_MainActivity_nativeAsset:
    stp x29, x30, [sp, #-80]!
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    mov x1, x2
    mov w24, w3
    bl AAssetManager_fromJava
    cbz x0, .Lasset_missing
    adrp x1, asset_name
    add x1, x1, :lo12:asset_name
    adrp x8, missing_asset_name
    add x8, x8, :lo12:missing_asset_name
    cmp w24, #2
    csel x1, x1, x8, ne
    mov w2, #3
    bl AAssetManager_open
    cbz x0, .Lasset_missing
    mov x19, x0
    bl AAsset_getLength64
    mov x20, x0
    mov x0, x19
    bl AAsset_getBuffer
    mov x21, x0
    cbz x0, .Lasset_failed
    ldr w22, [x0]
    mov x0, x19
    bl AAsset_getBuffer
    cmp x0, x21
    b.ne .Lasset_failed
    mov x0, x19
    add x1, sp, #64
    mov x2, #4
    bl AAsset_read
    cmp w0, #4
    b.ne .Lasset_failed
    ldr w8, [sp, #64]
    cmp w8, w22
    b.ne .Lasset_failed
    mov x0, x19
    mov x1, #1
    mov w2, #0
    bl AAsset_seek64
    cmp x0, #1
    b.ne .Lasset_failed
    mov x0, x19
    bl AAsset_getRemainingLength64
    add x0, x0, #1
    cmp x0, x20
    b.ne .Lasset_failed
    mov x0, x19
    bl AAsset_close
    cmp w24, #1
    b.eq .Lasset_closed_read
    orr x0, x22, x20, lsl #32
    b .Lasset_return
.Lasset_closed_read:
    ldr w0, [x21]
    b .Lasset_return
.Lasset_failed:
    mov x0, x19
    bl AAsset_close
.Lasset_missing:
    mov x0, #-1
.Lasset_return:
    ldp x23, x24, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #80
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_nativeAsset, .-Java_com_trebledot_stone_nativebridge_MainActivity_nativeAsset

.section .rodata
asset_name: .asciz "native-check.txt"
missing_asset_name: .asciz "stone-native-bridge-missing.txt"
.section .note.GNU-stack,"",%progbits
