/* Axiovarn KERNEL-INTERNAL restart codes. NEVER returned to user space and NEVER included by
 * user-visible headers or libc. Same numbers as Linux's kernel-internal ERESTART* (not in any
 * uapi header, so they cannot be verified against the host; see docs/SYSCALL-ABI.md).
 *
 * They are below AX_MAX_ERRNO (4095), so AX_IS_ERR() treats them as ordinary errors: a handler
 * may return -AX_ERESTARTSYS, and the syscall exit/signal-delivery path MUST convert it before
 * the value reaches user rax: restart the call (rewind user rip by the syscall instruction) or
 * return -AX_EINTR. Do not confuse with the real user errno AX_ERESTART (85). */
#ifndef AX_ERRNO_INTERNAL_H
#define AX_ERRNO_INTERNAL_H

#define AX_ERESTARTSYS          512  /* restart if no handler, or handler has SA_RESTART; else EINTR */
#define AX_ERESTARTNOINTR       513  /* always restart (even with a handler) */
#define AX_ERESTARTNOHAND       514  /* restart only if no handler ran; else EINTR */
#define AX_ERESTART_RESTARTBLOCK 516 /* restart through the restart_syscall mechanism */

/* True for any internal restart code (r is an ax_sysret_t / long). */
#define AX_IS_ERESTART(r) ((r) <= -512 && (r) >= -516 && (r) != -515)

#endif /* AX_ERRNO_INTERNAL_H */
