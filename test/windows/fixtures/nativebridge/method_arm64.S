.text
.p2align 2
.global Java_com_trebledot_stone_nativebridge_MainActivity_methodOriginal
.type Java_com_trebledot_stone_nativebridge_MainActivity_methodOriginal,%function
Java_com_trebledot_stone_nativebridge_MainActivity_methodOriginal:
    mov w0, #41
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_methodOriginal, .-Java_com_trebledot_stone_nativebridge_MainActivity_methodOriginal

.global Java_com_trebledot_stone_nativebridge_MainActivity_methodReplacement
.type Java_com_trebledot_stone_nativebridge_MainActivity_methodReplacement,%function
Java_com_trebledot_stone_nativebridge_MainActivity_methodReplacement:
    mov w0, #42
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_methodReplacement, .-Java_com_trebledot_stone_nativebridge_MainActivity_methodReplacement

.global Java_com_trebledot_stone_nativebridge_MainActivity_methodView
.type Java_com_trebledot_stone_nativebridge_MainActivity_methodView,%function
Java_com_trebledot_stone_nativebridge_MainActivity_methodView:
    stp x29, x30, [sp, #-32]!
    stp x19, x20, [sp, #16]
    mov x19, x0
    mov x20, x2
    ldr x8, [x0]
    ldr x8, [x8, #48]
    adrp x1, executable_name
    add x1, x1, :lo12:executable_name
    blr x8
    mov x1, x0
    mov x0, x19
    adrp x2, method_field
    add x2, x2, :lo12:method_field
    adrp x3, long_signature
    add x3, x3, :lo12:long_signature
    ldr x8, [x0]
    ldr x8, [x8, #752]
    blr x8
    mov x2, x0
    mov x0, x19
    mov x1, x20
    ldr x8, [x0]
    ldr x8, [x8, #808]
    blr x8
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_methodView, .-Java_com_trebledot_stone_nativebridge_MainActivity_methodView

.global Java_com_trebledot_stone_nativebridge_MainActivity_methodEntry
.type Java_com_trebledot_stone_nativebridge_MainActivity_methodEntry,%function
Java_com_trebledot_stone_nativebridge_MainActivity_methodEntry:
    ldr x0, [x2, #16]
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_methodEntry, .-Java_com_trebledot_stone_nativebridge_MainActivity_methodEntry

.global Java_com_trebledot_stone_nativebridge_MainActivity_replaceMethod
.type Java_com_trebledot_stone_nativebridge_MainActivity_replaceMethod,%function
Java_com_trebledot_stone_nativebridge_MainActivity_replaceMethod:
    str x3, [x2, #16]
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_replaceMethod, .-Java_com_trebledot_stone_nativebridge_MainActivity_replaceMethod

.global Java_com_trebledot_stone_nativebridge_MainActivity_nativeLoad
.type Java_com_trebledot_stone_nativebridge_MainActivity_nativeLoad,%function
Java_com_trebledot_stone_nativebridge_MainActivity_nativeLoad:
    stp x29, x30, [sp, #-48]!
    stp x19, x20, [sp, #16]
    mov x19, x0
    mov w20, w3
    str x2, [sp, #32]
    adrp x1, system_name
    add x1, x1, :lo12:system_name
    ldr x8, [x0]
    ldr x8, [x8, #48]
    blr x8
    mov x1, x0
    mov x0, x19
    adrp x2, load_name
    add x2, x2, :lo12:load_name
    adrp x8, load_library_name
    add x8, x8, :lo12:load_library_name
    cmp w20, #0
    csel x2, x2, x8, ne
    adrp x3, load_signature
    add x3, x3, :lo12:load_signature
    ldr x8, [x0]
    ldr x8, [x8, #904]
    mov x20, x1
    blr x8
    mov x2, x0
    mov x0, x19
    mov x1, x20
    add x3, sp, #32
    ldr x8, [x0]
    ldr x8, [x8, #1144]
    blr x8
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_nativeLoad, .-Java_com_trebledot_stone_nativebridge_MainActivity_nativeLoad

.section .rodata
executable_name: .asciz "java/lang/reflect/Executable"
method_field: .asciz "artMethod"
long_signature: .asciz "J"
system_name: .asciz "java/lang/System"
load_name: .asciz "load"
load_library_name: .asciz "loadLibrary"
load_signature: .asciz "(Ljava/lang/String;)V"
.section .note.GNU-stack,"",%progbits
