.text
.p2align 2
.global Java_com_trebledot_stone_nativebridge_MainActivity_installSignalHook
.type Java_com_trebledot_stone_nativebridge_MainActivity_installSignalHook,%function
Java_com_trebledot_stone_nativebridge_MainActivity_installSignalHook:
    stp x29, x30, [sp, #-16]!
    mov w0, #11
    adrp x1, signal_action
    add x1, x1, :lo12:signal_action
    adrp x2, previous_segv
    add x2, x2, :lo12:previous_segv
    bl sigaction
    cbnz w0, 1f
    mov w0, #10
    adrp x1, signal_action
    add x1, x1, :lo12:signal_action
    adrp x2, previous_usr
    add x2, x2, :lo12:previous_usr
    bl sigaction
    cbnz w0, 1f
    mov w0, #1
    adrp x1, usr_mask
    add x1, x1, :lo12:usr_mask
    adrp x2, previous_mask
    add x2, x2, :lo12:previous_mask
    bl sigprocmask
1:  ldp x29, x30, [sp], #16
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_installSignalHook, .-Java_com_trebledot_stone_nativebridge_MainActivity_installSignalHook

.global Java_com_trebledot_stone_nativebridge_MainActivity_restoreSignalHook
.type Java_com_trebledot_stone_nativebridge_MainActivity_restoreSignalHook,%function
Java_com_trebledot_stone_nativebridge_MainActivity_restoreSignalHook:
    stp x29, x30, [sp, #-16]!
    mov w0, #11
    adrp x1, previous_segv
    add x1, x1, :lo12:previous_segv
    mov x2, #0
    bl sigaction
    cbnz w0, 1f
    mov w0, #2
    adrp x1, previous_mask
    add x1, x1, :lo12:previous_mask
    mov x2, #0
    bl sigprocmask
    cbnz w0, 1f
    mov w0, #10
    adrp x1, previous_usr
    add x1, x1, :lo12:previous_usr
    mov x2, #0
    bl sigaction
1:  ldp x29, x30, [sp], #16
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_restoreSignalHook, .-Java_com_trebledot_stone_nativebridge_MainActivity_restoreSignalHook

.global Java_com_trebledot_stone_nativebridge_MainActivity_raiseSignal
.type Java_com_trebledot_stone_nativebridge_MainActivity_raiseSignal,%function
Java_com_trebledot_stone_nativebridge_MainActivity_raiseSignal:
    mov w0, #10
    b raise
.size Java_com_trebledot_stone_nativebridge_MainActivity_raiseSignal, .-Java_com_trebledot_stone_nativebridge_MainActivity_raiseSignal

.global Java_com_trebledot_stone_nativebridge_MainActivity_signalHits
.type Java_com_trebledot_stone_nativebridge_MainActivity_signalHits,%function
Java_com_trebledot_stone_nativebridge_MainActivity_signalHits:
    adrp x8, signal_count
    ldr w0, [x8, :lo12:signal_count]
    ret
.size Java_com_trebledot_stone_nativebridge_MainActivity_signalHits, .-Java_com_trebledot_stone_nativebridge_MainActivity_signalHits

.type bridge_signal_handler,%function
bridge_signal_handler:
    adrp x8, signal_count
    ldr w9, [x8, :lo12:signal_count]
    add w9, w9, #1
    str w9, [x8, :lo12:signal_count]
    ret
.size bridge_signal_handler, .-bridge_signal_handler

.data
.p2align 3
signal_action:
    .word 4
    .word 0
    .xword bridge_signal_handler
    .xword 0
    .xword 0
usr_mask: .xword 512
.bss
.p2align 3
previous_segv: .skip 32
previous_usr: .skip 32
previous_mask: .skip 8
signal_count: .skip 4
.section .note.GNU-stack,"",%progbits
