/* SPDX-License-Identifier: MIT */
/* Probe of the HOST Linux for the signal/process-group argument rules that kernel/syscall/handlers.c implements (docs/SYSCALL-KERNEL.md
 * section 28 PROBED rows). It is an ORACLE CHECK, not a test of Axiovarn: run it by hand (probe_signals.sh), it is not part of run-all.
 * SAFETY: no signal is ever delivered (sig 0 or invalid sig only), no kill/tkill/tgkill with pid <= 0 except INT_MIN -> ESRCH,
 * no blocking call (rt_sigsuspend only with a bad pointer or bad size, which fail before blocking), no raise()/abort(), no setsid.
 * First it sets PR_SET_DUMPABLE 0 and RLIMIT_CORE 0, prints PR_GET_DUMPABLE and aborts the run (exit 3) unless it reads 0. */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static int pass, fail;
static void chk(const char *name, long got, long want)
{
    long e = got == -1 ? -(long)errno : got;
    if (e == want) { pass++; printf("AXV-TEST PASS probe.%s (%ld)\n", name, e); }
    else { fail++; printf("AXV-TEST FAIL probe.%s got %ld want %ld\n", name, e, want); }
}
#define SC(n, ...) ({ errno = 0; syscall(n, ##__VA_ARGS__); })

int main(void)
{
    struct rlimit z = { 0, 0 };
    if (prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) != 0 || setrlimit(RLIMIT_CORE, &z) != 0) { puts("probe: cannot disable core dumps, aborting (exit 3)"); return 3; }
    int d = prctl(PR_GET_DUMPABLE, 0, 0, 0, 0);
    printf("AXV-TEST probe PR_GET_DUMPABLE=%d RLIMIT_CORE=0\n", d);
    if (d != 0) { puts("probe: PR_GET_DUMPABLE is not 0, aborting (exit 3)"); return 3; }
    puts("AXV-TEST BEGIN probe_signals");
    long self = getpid(), far = 0x3fffffffL;   /* above pid_max: no such process */
    uint64_t mask = 0, old[4] = {0};
    /* kill: sig 0 (existence probe) and invalid sigs only; INT_MIN is the one non-positive pid */
    chk("kill_self_sig0", SC(SYS_kill, self, 0), 0);
    chk("kill_self_sig65_einval", SC(SYS_kill, self, 65), -EINVAL);
    chk("kill_self_sig_minus1_einval", SC(SYS_kill, self, -1), -EINVAL);
    chk("kill_int_min_pid_esrch", SC(SYS_kill, (long)INT_MIN, 0), -ESRCH);
    chk("kill_far_pid_esrch", SC(SYS_kill, far, 0), -ESRCH);
    chk("kill_pid_high_bits_ignored", SC(SYS_kill, (1L << 32) | self, 0), 0);
    chk("kill_sig_high_bits_ignored_2p32_is_sig0", SC(SYS_kill, self, 1L << 32), 0);
    chk("tkill_tid0_einval", SC(SYS_tkill, 0, 0), -EINVAL);
    chk("tkill_tid_minus1_einval", SC(SYS_tkill, -1, 0), -EINVAL);
    chk("tkill_self_sig65_einval", SC(SYS_tkill, self, 65), -EINVAL);
    chk("tkill_self_sig0", SC(SYS_tkill, self, 0), 0);
    chk("tgkill_tgid0_einval", SC(SYS_tgkill, 0, self, 0), -EINVAL);
    chk("tgkill_tid0_einval", SC(SYS_tgkill, self, 0, 0), -EINVAL);
    chk("tgkill_sig65_einval", SC(SYS_tgkill, self, self, 65), -EINVAL);
    chk("tgkill_self_pair_sig0", SC(SYS_tgkill, self, self, 0), 0);
    chk("tgkill_wrong_pair_esrch", SC(SYS_tgkill, self, 1, 0), -ESRCH);
    /* process groups and sessions (no setsid: it would change this process) */
    chk("getpgid_minus1_esrch", SC(SYS_getpgid, -1), -ESRCH);
    chk("getsid_minus1_esrch", SC(SYS_getsid, -1), -ESRCH);
    chk("getpgid_0_is_getpgrp", SC(SYS_getpgid, 0) == SC(SYS_getpgrp), 1);
    chk("getpgid_high_bits_ignored_is_self", SC(SYS_getpgid, 1L << 32) == SC(SYS_getpgrp), 1);
    chk("setpgid_negative_pid_einval", SC(SYS_setpgid, -1, 0), -EINVAL);
    chk("setpgid_negative_pgid_einval", SC(SYS_setpgid, 0, -1), -EINVAL);
    chk("setpgid_far_pid_esrch", SC(SYS_setpgid, far, 0), -ESRCH);
    /* rt_sigaction / rt_sigprocmask / rt_sigsuspend: query-only or failing before any change */
    chk("sigaction_size4_einval", SC(SYS_rt_sigaction, 10, 0, 0, 4), -EINVAL);
    chk("sigaction_sig0_einval", SC(SYS_rt_sigaction, 0, 0, 0, 8), -EINVAL);
    chk("sigaction_sig65_einval", SC(SYS_rt_sigaction, 65, 0, 0, 8), -EINVAL);
    chk("sigaction_sig_high_bits_ignored_query", SC(SYS_rt_sigaction, (1L << 32) | 10, 0, old, 8), 0);
    chk("sigaction_sig9_new_action_einval", SC(SYS_rt_sigaction, 9, old, 0, 8), -EINVAL);
    chk("sigaction_sig19_new_action_einval", SC(SYS_rt_sigaction, 19, old, 0, 8), -EINVAL);
    chk("sigaction_sig9_query_only_ok", SC(SYS_rt_sigaction, 9, 0, old, 8), 0);
    chk("sigaction_unmapped_new_action_efault", SC(SYS_rt_sigaction, 10, 8, 0, 8), -EFAULT);
    chk("sigprocmask_size4_einval", SC(SYS_rt_sigprocmask, 0, 0, 0, 4), -EINVAL);
    chk("sigprocmask_size_checked_before_how", SC(SYS_rt_sigprocmask, 3, &mask, 0, 4), -EINVAL);
    chk("sigprocmask_bad_how_with_set_einval", SC(SYS_rt_sigprocmask, 3, &mask, 0, 8), -EINVAL);
    chk("sigprocmask_bad_how_without_set_ok", SC(SYS_rt_sigprocmask, 9, 0, &mask, 8), 0);
    chk("sigprocmask_unmapped_set_efault", SC(SYS_rt_sigprocmask, 0, 8, 0, 8), -EFAULT);
    chk("sigsuspend_size4_einval", SC(SYS_rt_sigsuspend, &mask, 4), -EINVAL);
    chk("sigsuspend_bad_pointer_efault", SC(SYS_rt_sigsuspend, 8, 8), -EFAULT);
    printf("AXV-TEST END probe_signals pass=%d fail=%d skip=0\n", pass, fail);
    return fail ? 1 : 0;
}
