.code

extern tsukuyomiCameraHook : proc
extern tsukuyomiCameraTrampoline : qword

tsukuyomiCameraTrampolineEntry proc
    push rbp
    mov rbp, rsp
    and rsp, -10h

    push rax
    push rax
    push rcx
    push rdx
    push r8
    push r9
    push r10
    push r11

    sub rsp, 60h
    movdqu [rsp + 00h], xmm0
    movdqu [rsp + 10h], xmm1
    movdqu [rsp + 20h], xmm2
    movdqu [rsp + 30h], xmm3
    movdqu [rsp + 40h], xmm4
    movdqu [rsp + 50h], xmm5

    sub rsp, 20h
    mov rcx, rdi
    mov rdx, rbx
    lea r8, [rbp + 8]
    call tsukuyomiCameraHook
    add rsp, 20h

    movdqu xmm0, [rsp + 00h]
    movdqu xmm1, [rsp + 10h]
    movdqu xmm2, [rsp + 20h]
    movdqu xmm3, [rsp + 30h]
    movdqu xmm4, [rsp + 40h]
    movdqu xmm5, [rsp + 50h]
    add rsp, 60h

    pop r11
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rcx
    pop rax
    pop rax

    mov rsp, rbp
    pop rbp

    jmp qword ptr [tsukuyomiCameraTrampoline]
tsukuyomiCameraTrampolineEntry endp

extern tsukuyomiPlayerViewHook : proc
extern tsukuyomiPlayerViewTrampoline : qword

tsukuyomiPlayerViewTrampolineEntry proc FRAME
    sub rsp, 0B8h
    .allocstack 0B8h
    .endprolog

    mov [rsp + 80h], rcx
    mov [rsp + 88h], rdx
    mov [rsp + 90h], r8
    mov [rsp + 98h], r9
    mov [rsp + 0A0h], r10
    mov [rsp + 0A8h], r11
    movdqu [rsp + 20h], xmm0
    movdqu [rsp + 30h], xmm1
    movdqu [rsp + 40h], xmm2
    movdqu [rsp + 50h], xmm3
    movdqu [rsp + 60h], xmm4
    movdqu [rsp + 70h], xmm5

    call tsukuyomiPlayerViewHook

    movdqu xmm0, [rsp + 20h]
    movdqu xmm1, [rsp + 30h]
    movdqu xmm2, [rsp + 40h]
    movdqu xmm3, [rsp + 50h]
    movdqu xmm4, [rsp + 60h]
    movdqu xmm5, [rsp + 70h]
    mov rcx, [rsp + 80h]
    mov rdx, [rsp + 88h]
    mov r8, [rsp + 90h]
    mov r9, [rsp + 98h]
    mov r10, [rsp + 0A0h]
    mov r11, [rsp + 0A8h]

    add rsp, 0B8h
    jmp qword ptr [tsukuyomiPlayerViewTrampoline]
tsukuyomiPlayerViewTrampolineEntry endp

extern tsukuyomiOnPacketSend : proc
extern tsukuyomiPacketSendTrampoline : qword

tsukuyomiPacketSendTrampolineEntry proc FRAME
    sub rsp, 0B8h
    .allocstack 0B8h
    .endprolog

    mov [rsp + 80h], rcx
    mov [rsp + 88h], rdx
    mov [rsp + 90h], r8
    mov [rsp + 98h], r9
    mov [rsp + 0A0h], r10
    mov [rsp + 0A8h], r11
    movdqu [rsp + 20h], xmm0
    movdqu [rsp + 30h], xmm1
    movdqu [rsp + 40h], xmm2
    movdqu [rsp + 50h], xmm3
    movdqu [rsp + 60h], xmm4
    movdqu [rsp + 70h], xmm5

    xchg rcx, rdx
    call tsukuyomiOnPacketSend

    movdqu xmm0, [rsp + 20h]
    movdqu xmm1, [rsp + 30h]
    movdqu xmm2, [rsp + 40h]
    movdqu xmm3, [rsp + 50h]
    movdqu xmm4, [rsp + 60h]
    movdqu xmm5, [rsp + 70h]

    test rax, rax
    mov rcx, [rsp + 80h]
    mov rdx, [rsp + 88h]
    mov r8, [rsp + 90h]
    mov r9, [rsp + 98h]
    mov r10, [rsp + 0A0h]
    mov r11, [rsp + 0A8h]
    jz packet_send_go
    xor eax, eax
    add rsp, 0B8h
    ret
packet_send_go:
    add rsp, 0B8h
    jmp qword ptr [tsukuyomiPacketSendTrampoline]

tsukuyomiPacketSendTrampolineEntry endp

extern tsukuyomiSessionTickFinished : proc
extern tsukuyomiSessionTickFirstTrampoline : qword
extern tsukuyomiSessionTickCatchupTrampoline : qword

SESSION_TICK_FINISH macro entryName, sessionReg, branchNumber, trampolineName
entryName proc
    pushfq
    push rax
    push rcx
    push rdx
    push r8
    push r9
    push r10
    push r11
    sub rsp, 80h
    movdqu [rsp + 20h], xmm0
    movdqu [rsp + 30h], xmm1
    movdqu [rsp + 40h], xmm2
    movdqu [rsp + 50h], xmm3
    movdqu [rsp + 60h], xmm4
    movdqu [rsp + 70h], xmm5
    mov rcx, sessionReg
    mov edx, branchNumber
    call tsukuyomiSessionTickFinished
    movdqu xmm0, [rsp + 20h]
    movdqu xmm1, [rsp + 30h]
    movdqu xmm2, [rsp + 40h]
    movdqu xmm3, [rsp + 50h]
    movdqu xmm4, [rsp + 60h]
    movdqu xmm5, [rsp + 70h]
    add rsp, 80h
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdx
    pop rcx
    pop rax
    popfq
    jmp qword ptr [trampolineName]
entryName endp
endm

SESSION_TICK_FINISH tsukuyomiSessionTickFirstEntry, rbx, 1, tsukuyomiSessionTickFirstTrampoline
SESSION_TICK_FINISH tsukuyomiSessionTickCatchupEntry, rbx, 2, tsukuyomiSessionTickCatchupTrampoline

end
