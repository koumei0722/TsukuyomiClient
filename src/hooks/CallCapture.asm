.code

PUBLIC tsukuyomiCallCaptureXmm2
tsukuyomiCallCaptureXmm2 proc frame
    push rbx
    .pushreg rbx
    sub rsp, 20h
    .allocstack 20h
    .endprolog
    mov rbx, r9
    mov rax, rcx
    mov rcx, rdx
    mov edx, r8d
    call rax
    movss dword ptr [rbx], xmm2
    add rsp, 20h
    pop rbx
    ret
tsukuyomiCallCaptureXmm2 endp

end
