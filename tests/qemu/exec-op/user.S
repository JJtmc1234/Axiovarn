/* SPDX-License-Identifier: MIT */
/* Ring 3 probe for tests/qemu/exec-op: static code at 0x401000, entered by ax_first_user_boot (argv "/init", envp "PATH=/bin").
 * It reads what the loader built and prints an AXV-TEST verdict through write(1): argc/argv/envp from the stack, the data
 * segment pattern at 0x403000, the zeroed bss above it (second page), and a write into the RW data page. exit(0) only if
 * every check held, exit(1) otherwise. */
	.text
	.globl _start
_start:
	movq (%rsp), %rax              /* argc == 1 */
	cmpq $1, %rax
	jne fail
	movq 8(%rsp), %rdi             /* argv[0] == "/init" */
	cmpb $'/', (%rdi)
	jne fail
	cmpb $'i', 1(%rdi)
	jne fail
	cmpq $0, 16(%rsp)              /* argv NULL */
	jne fail
	movq 24(%rsp), %rdi            /* envp[0] == "PATH=/bin" */
	cmpb $'P', (%rdi)
	jne fail
	cmpb $'=', 4(%rdi)
	jne fail
	movabs $0x403000, %rbx
	movabs $0xDEADBEEFCAFEF00D, %rax   /* data bytes 0x10..0x17 */
	cmpq %rax, 0x10(%rbx)
	jne fail
	cmpb $0x0f, 0x0f(%rbx)         /* last pattern byte of the first 16 */
	jne fail
	cmpq $0, 0x18(%rbx)            /* file-backed zeros past the pattern */
	jne fail
	cmpq $0, 0x20(%rbx)            /* bss in the same page */
	jne fail
	cmpq $0, 0x1000(%rbx)          /* bss in the second page */
	jne fail
	cmpq $0, 0x1ff8(%rbx)          /* last word of the segment */
	jne fail
	movq $0x1234, 0x28(%rbx)       /* RW data page is writable from ring 3 */
#ifdef NEG_PROBE   /* negative control: the probe must then report FAIL and exit 1 */
	cmpq $0x1235, 0x28(%rbx)
#else
	cmpq $0x1234, 0x28(%rbx)
#endif
	jne fail
	leaq okmsg(%rip), %rsi
	movl $okmsg_end - okmsg, %edx
	xorl %r12d, %r12d
	jmp say
fail:
	leaq failmsg(%rip), %rsi
	movl $failmsg_end - failmsg, %edx
	movl $1, %r12d
say:
	movl $1, %edi
	movl $1, %eax                  /* write(1, msg, len) */
	syscall
	movl %r12d, %edi
	movl $231, %eax                /* exit_group(status) */
	syscall
1:	jmp 1b
okmsg:
	.ascii "AXV-TEST PASS exec_ring3.probe\nAXV-TEST END exec_ring3 pass=1 fail=0 skip=0\n"
okmsg_end:
failmsg:
	.ascii "AXV-TEST FAIL exec_ring3.probe\nAXV-TEST END exec_ring3 pass=0 fail=1 skip=0\n"
failmsg_end:
