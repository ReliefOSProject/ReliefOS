.section .text, "ax"
.global syscall0
.type syscall0, @function
syscall0:
    mov %rdi, %rax
    syscall
    ret

.global syscall1
.type syscall1, @function
syscall1:
    mov %rdi, %rax
    mov %rsi, %rdi
    syscall
    ret

.global syscall2
.type syscall2, @function
syscall2:
    mov %rdi, %rax
    mov %rsi, %rdi
    mov %rdx, %rsi
    syscall
    ret

.global syscall3
.type syscall3, @function
syscall3:
    mov %rdi, %rax
    mov %rsi, %rdi
    mov %rdx, %rsi
    mov %rcx, %rdx
    syscall
    ret

.global syscall6
.type syscall6, @function
syscall6:
    mov %rdi, %rax
    mov %rsi, %rdi
    mov %rdx, %rsi
    mov %rcx, %rdx
    mov %r8, %r10
    mov %r9, %r8
    mov 8(%rsp), %r9
    syscall
    ret

/*
 * Signal-handler return trampoline. The kernel writes its address as the
 * return address of an installed handler. When the handler executes `ret`,
 * control lands here with rsp = rt_sigframe_base + 8; rt_sigreturn recovers
 * frame_base as rsp - 8 and restores the interrupted context.
 */
.section .text, "ax"
.global reliefos_rt_sigreturn_trampoline
.type reliefos_rt_sigreturn_trampoline, @function
reliefos_rt_sigreturn_trampoline:
    mov $15, %rax
    syscall
1:
    hlt
    jmp 1b
.size reliefos_rt_sigreturn_trampoline, .-reliefos_rt_sigreturn_trampoline
