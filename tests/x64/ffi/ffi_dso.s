/* ffi_dso.s - x86-64 System V shared-library fixture for the x64 FFI tests.
 *
 * Freestanding (no libc, no relocations beyond a RIP-relative string): built
 * once with the cross assembler/linker and committed as libhffi_dso.so so the
 * x64 test suite needs no C compiler, linker or network at test time:
 *
 *   as --64 -o ffi_dso.o ffi_dso.s
 *   ld -shared -soname libhffi_dso.so -o libhffi_dso.so ffi_dso.o
 *
 * The integer-returning functions compute in 32-bit registers, so the upper
 * 32 bits of RAX are zeroed on return exactly like a real C compiler's `int`
 * result (the x86-64 ABI leaves them undefined).  That makes the header /
 * --ffi-abi s32-vs-u32/raw distinction observable (hf_neg(7) = -7 vs
 * 4294967289).
 */
	.text

	.p2align 4
	.globl hf_add
	.type hf_add, @function
hf_add:
	movl %edi, %eax
	addl %esi, %eax
	ret
	.size hf_add, .-hf_add

	.p2align 4
	.globl hf_neg
	.type hf_neg, @function
hf_neg:
	movl %edi, %eax
	negl %eax
	ret
	.size hf_neg, .-hf_neg

	.p2align 4
	.globl hf_umul
	.type hf_umul, @function
hf_umul:
	movl %edi, %eax
	imull %esi, %eax
	ret
	.size hf_umul, .-hf_umul

	.p2align 4
	.globl hf_big
	.type hf_big, @function
hf_big:
	movq %rdi, %rax
	ret
	.size hf_big, .-hf_big

	.p2align 4
	.globl hf_strlen
	.type hf_strlen, @function
hf_strlen:
	xorl %eax, %eax
.Lhf_strlen_loop:
	cmpb $0, (%rdi,%rax)
	je .Lhf_strlen_done
	incq %rax
	jmp .Lhf_strlen_loop
.Lhf_strlen_done:
	ret
	.size hf_strlen, .-hf_strlen

	.p2align 4
	.globl hf_greeting
	.type hf_greeting, @function
hf_greeting:
	leaq .Lhf_greeting(%rip), %rax
	ret
	.size hf_greeting, .-hf_greeting

	.p2align 4
	.globl hf_null_cstr
	.type hf_null_cstr, @function
hf_null_cstr:
	xorl %eax, %eax
	ret
	.size hf_null_cstr, .-hf_null_cstr

	.p2align 4
	.globl hf_is_even
	.type hf_is_even, @function
hf_is_even:
	movl %edi, %eax
	andl $1, %eax
	xorl $1, %eax
	ret
	.size hf_is_even, .-hf_is_even

	/* Declared `bool` in the header: returns 2, which H must normalise to
	 * true (low 32 bits non-zero). */
	.p2align 4
	.globl hf_truthy
	.type hf_truthy, @function
hf_truthy:
	movl $2, %eax
	ret
	.size hf_truthy, .-hf_truthy

	/* Declared `bool`: RAX has bit 32 set but the low 32 bits are zero, so
	 * H's 32-bit bool normalisation must yield false. */
	.p2align 4
	.globl hf_lowzero
	.type hf_lowzero, @function
hf_lowzero:
	movabsq $0x100000000, %rax
	ret
	.size hf_lowzero, .-hf_lowzero

	.p2align 4
	.globl hf_noop
	.type hf_noop, @function
hf_noop:
	ret
	.size hf_noop, .-hf_noop

	.p2align 4
	.globl hf_scale
	.type hf_scale, @function
hf_scale:
	mulsd %xmm1, %xmm0
	ret
	.size hf_scale, .-hf_scale

	/* hf_mix(a: RDI, x: XMM0, b: RSI, y: XMM1) = x * b + y + a */
	.p2align 4
	.globl hf_mix
	.type hf_mix, @function
hf_mix:
	cvtsi2sdl %esi, %xmm2
	mulsd %xmm2, %xmm0
	addsd %xmm1, %xmm0
	cvtsi2sdl %edi, %xmm2
	addsd %xmm2, %xmm0
	ret
	.size hf_mix, .-hf_mix

	.p2align 4
	.globl hf_sum6
	.type hf_sum6, @function
hf_sum6:
	leaq (%rdi,%rsi), %rax
	addq %rdx, %rax
	addq %rcx, %rax
	addq %r8, %rax
	addq %r9, %rax
	ret
	.size hf_sum6, .-hf_sum6

	/* 10 integer args: a..f in RDI..R9, g..j on the stack at [rsp+8..32]. */
	.p2align 4
	.globl hf_sum10
	.type hf_sum10, @function
hf_sum10:
	leaq (%rdi,%rsi), %rax
	addq %rdx, %rax
	addq %rcx, %rax
	addq %r8, %rax
	addq %r9, %rax
	addq 8(%rsp), %rax
	addq 16(%rsp), %rax
	addq 24(%rsp), %rax
	addq 32(%rsp), %rax
	ret
	.size hf_sum10, .-hf_sum10

	/* 9 double args: a..h in XMM0..7, i on the stack at [rsp+8]. */
	.p2align 4
	.globl hf_sum9d
	.type hf_sum9d, @function
hf_sum9d:
	addsd %xmm1, %xmm0
	addsd %xmm2, %xmm0
	addsd %xmm3, %xmm0
	addsd %xmm4, %xmm0
	addsd %xmm5, %xmm0
	addsd %xmm6, %xmm0
	addsd %xmm7, %xmm0
	addsd 8(%rsp), %xmm0
	ret
	.size hf_sum9d, .-hf_sum9d

	/* Mixed stack args: a..g are 7 integers (g on the stack) and x1..x9 are
	 * 9 doubles (x9 on the stack).  Source order puts g at [rsp+8] and x9 at
	 * [rsp+16]; returns (a+..+g) + (x1+..+x9) as a double. */
	.p2align 4
	.globl hf_mix_stack
	.type hf_mix_stack, @function
hf_mix_stack:
	leaq (%rdi,%rsi), %rax
	addq %rdx, %rax
	addq %rcx, %rax
	addq %r8, %rax
	addq %r9, %rax
	addq 8(%rsp), %rax
	cvtsi2sdq %rax, %xmm8
	addsd %xmm0, %xmm8
	addsd %xmm1, %xmm8
	addsd %xmm2, %xmm8
	addsd %xmm3, %xmm8
	addsd %xmm4, %xmm8
	addsd %xmm5, %xmm8
	addsd %xmm6, %xmm8
	addsd %xmm7, %xmm8
	addsd 16(%rsp), %xmm8
	movapd %xmm8, %xmm0
	ret
	.size hf_mix_stack, .-hf_mix_stack

	.section .rodata
.Lhf_greeting:
	.asciz "hello from C"

	.section .note.GNU-stack,"",@progbits
