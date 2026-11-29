/* SPDX-License-Identifier: MIT */
/* Linked into every host test binary of kernel/fs: a crashing test must never produce a core dump (systemd-coredump,
 * desktop popup). The binary itself turns dumping off before main: prctl(PR_SET_DUMPABLE, 0) (an execve would reset
 * it, so a wrapper cannot do this), RLIMIT_CORE 0, and the sanitizers exit instead of abort(). */
#include <sys/prctl.h>
#include <sys/resource.h>

__attribute__((constructor)) static void axiovarn_test_nodump(void)
{
    struct rlimit rl = { 0, 0 };
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    setrlimit(RLIMIT_CORE, &rl);
}

/* ASan/UBSan defaults compiled into the binary (an ASAN_OPTIONS in the environment still adds to these). */
const char *__asan_default_options(void) { return "abort_on_error=0:disable_coredump=1"; }
const char *__ubsan_default_options(void) { return "abort_on_error=0"; }
