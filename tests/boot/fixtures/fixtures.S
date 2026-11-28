/* SPDX-License-Identifier: MIT */
# Boot-sector test guests for the Axiovarn QEMU boot harness (T004, L08-W06).
# One source, one guest per -defsym CASE=<n>. Built by build.sh (GNU as + ld, no nasm).
# Real mode, loaded by BIOS at 0x7C00. All output goes to COM1 (0x3F8) as raw bytes.
#   CASE=1 pass       BEGIN, 2 PASS, END pass=2 fail=0 skip=0
#   CASE=2 fail       1 PASS, 1 FAIL, END pass=1 fail=1 skip=0
#   CASE=3 skip       1 PASS, 1 SKIP, END pass=1 fail=0 skip=1
#   CASE=4 no-end      BEGIN, 1 PASS, then cli;hlt forever (no END)
#   CASE=5 hang       BEGIN, 1 PASS, then busy loop with interrupts on (no END)
#   CASE=6 triple-fault BEGIN, 1 PASS, then zero-limit IDT + int3 => triple fault
#   CASE=7 partial    BEGIN, 1 PASS, then a line cut off mid-marker, then hang
#   CASE=9 exit-ok    like pass, then outb 0x10 to port 0xF4 (isa-debug-exit => QEMU rc 33)
#   CASE=10 exit-fail like fail, then outb 0x11 to port 0xF4 (isa-debug-exit => QEMU rc 35)
#   CASE=8 badcount   BEGIN, 1 PASS, END claims pass=2 (count mismatch)
        .code16
        .text
        .globl _start
_start:
        cli
        xorw    %ax, %ax
        movw    %ax, %ds
        movw    %ax, %ss
        movw    $0x7C00, %sp
        cld
        # COM1: 115200 8N1, FIFO on (QEMU ignores most of it, real UARTs need it)
        movw    $0x3F9, %dx
        xorb    %al, %al
        outb    %al, %dx
        movw    $0x3FB, %dx
        movb    $0x80, %al
        outb    %al, %dx
        movw    $0x3F8, %dx
        movb    $1, %al
        outb    %al, %dx
        movw    $0x3F9, %dx
        xorb    %al, %al
        outb    %al, %dx
        movw    $0x3FB, %dx
        movb    $0x03, %al
        outb    %al, %dx

.if CASE >= 11
        # CASE 11/12 print no AXV-TEST BEGIN; they are not suite fixtures
.else
        movw    $s_begin, %si
        call    puts
.endif

.if CASE == 1
        movw    $s_pass_a, %si
        call    puts
        movw    $s_pass_b, %si
        call    puts
        movw    $s_end_2_0_0, %si
        call    puts
        jmp     halt
.elseif CASE == 2
        movw    $s_pass_a, %si
        call    puts
        movw    $s_fail_b, %si
        call    puts
        movw    $s_end_1_1_0, %si
        call    puts
        jmp     halt
.elseif CASE == 3
        movw    $s_pass_a, %si
        call    puts
        movw    $s_skip_b, %si
        call    puts
        movw    $s_end_1_0_1, %si
        call    puts
        jmp     halt
.elseif CASE == 4
        movw    $s_pass_a, %si
        call    puts
        jmp     halt
.elseif CASE == 5
        movw    $s_pass_a, %si
        call    puts
        sti
1:      jmp     1b
.elseif CASE == 6
        movw    $s_pass_a, %si
        call    puts
        lidt    idt_zero
        int3
        jmp     halt            # not reached
.elseif CASE == 7
        movw    $s_pass_a, %si
        call    puts
        movw    $s_cut, %si
        call    puts
        sti
1:      jmp     1b
.elseif CASE == 8
        movw    $s_pass_a, %si
        call    puts
        movw    $s_end_2_0_0, %si
        call    puts
        jmp     halt
.elseif CASE == 9
        movw    $s_pass_a, %si
        call    puts
        movw    $s_pass_b, %si
        call    puts
        movw    $s_end_2_0_0, %si
        call    puts
        movw    $0xF4, %dx
        movb    $0x10, %al
        outb    %al, %dx
        jmp     halt            # reached only if no isa-debug-exit device
.elseif CASE == 10
        movw    $s_pass_a, %si
        call    puts
        movw    $s_fail_b, %si
        call    puts
        movw    $s_end_1_1_0, %si
        call    puts
        movw    $0xF4, %dx
        movb    $0x11, %al
        outb    %al, %dx
        jmp     halt
.elseif CASE == 11
        # panic-exit: a kernel panic line with no AXV-TEST markers, then exit 35
        movw    $s_panic, %si
        call    puts
        movw    $0xF4, %dx
        movb    $0x11, %al
        outb    %al, %dx
        jmp     halt
.elseif CASE == 12
        # hello-exit: a banner with no AXV-TEST markers, then exit 33
        movw    $s_hello, %si
        call    puts
        movw    $0xF4, %dx
        movb    $0x10, %al
        outb    %al, %dx
        jmp     halt
.else
        .error "set --defsym CASE=1..12"
.endif

halt:   cli
1:      hlt
        jmp     1b

# puts: write NUL-terminated string at DS:SI to COM1, waiting for THR empty.
puts:
        lodsb
        testb   %al, %al
        jz      2f
        movb    %al, %ah
        movw    $0x3FD, %dx
1:      inb     %dx, %al
        testb   $0x20, %al
        jz      1b
        movw    $0x3F8, %dx
        movb    %ah, %al
        outb    %al, %dx
        jmp     puts
2:      ret

idt_zero:
        .word   0
        .long   0

s_begin:     .asciz "AXV-TEST BEGIN fx\n"
s_pass_a:    .asciz "AXV-TEST PASS fx.a\n"
s_pass_b:    .asciz "AXV-TEST PASS fx.b\n"
s_fail_b:    .asciz "AXV-TEST FAIL fx.b expected_1_got_2\n"
s_skip_b:    .asciz "AXV-TEST SKIP fx.b no_device\n"
s_panic:     .asciz "AXIOVARN PANIC: userspace: /init not found in initramfs\n"
s_hello:     .asciz "init: hello\n"
s_cut:       .asciz "AXV-TEST PA"
s_end_2_0_0: .asciz "AXV-TEST END fx pass=2 fail=0 skip=0\n"
s_end_1_1_0: .asciz "AXV-TEST END fx pass=1 fail=1 skip=0\n"
s_end_1_0_1: .asciz "AXV-TEST END fx pass=1 fail=0 skip=1\n"

        .org    510
        .word   0xAA55
