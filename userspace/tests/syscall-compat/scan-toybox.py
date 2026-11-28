#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Static scan: which Linux syscalls can toybox commands reach? (HOST-TOOL, not a trace.)

Usage:
  scan-toybox.py TOYBOX_SRC_DIR SYSCALL_H     JSON report on stdout
  scan-toybox.py --self-test                  run against a built-in fixture, exit 0 on success

TOYBOX_SRC_DIR is an extracted toybox source tree (e.g. toybox-0.8.12/) containing lib/*.c, main.c
and toys/<group>/<command>.c. SYSCALL_H is kernel/include/ax/syscall.h (the AX_LINUX_SYSCALLS table).
Run with `python3 -I`. It only reads files; it builds and runs nothing from the tree.
Extract the tarball into a new empty directory first and never modify the tarball.

Method: strip comments/strings, find calls to libc functions per command, map them to the x86-64
syscalls musl would issue (table M below), add explicit syscall(SYS_x / __NR_x) uses, diff against
the subset. Sets: T1 = commands whose config block has `default y`; T2 = other commands under
toys/ except pending/android/example; PENDING = toys/pending. lib/*.c and main.c are shared helpers:
reported as common_lib, and syscalls only reachable that way have an empty command list in
<SET>_per_syscall_commands. Limits: name matching, hand-written table, no flags, no run-time trace.
Output keys: common_lib, counts, <SET>_syscalls, <SET>_not_in_subset, <SET>_per_syscall_commands."""
import re, sys, os, json, glob
M = {  # libc function -> syscalls (musl x86-64); a function maps to the set it may issue
 'open':['openat'],'openat':['openat'],'creat':['openat'],'close':['close'],'read':['read'],'write':['write'],
 'readv':['readv'],'writev':['writev'],'pread':['pread64'],'pwrite':['pwrite64'],'lseek':['lseek'],
 'fopen':['openat','read','write','close','fcntl'],'fread':['read'],'fwrite':['write'],'fgets':['read'],'printf':['write','writev'],'fprintf':['write','writev'],
 'puts':['write','writev'],'putchar':['write','writev'],'fflush':['write','writev'],'fclose':['close'],
 'stat':['newfstatat'],'lstat':['newfstatat'],'fstat':['fstat'],'fstatat':['newfstatat'],'fstatfs':['fstatfs'],'statfs':['statfs'],'statvfs':['statfs'],'fstatvfs':['fstatfs'],
 'access':['faccessat'],'faccessat':['faccessat'],'readlink':['readlinkat'],'readlinkat':['readlinkat'],'realpath':['openat','readlinkat','fcntl'],
 'mkdir':['mkdirat'],'mkdirat':['mkdirat'],'rmdir':['unlinkat'],'unlink':['unlinkat'],'unlinkat':['unlinkat'],'remove':['unlinkat'],
 'rename':['renameat'],'renameat':['renameat'],'link':['linkat'],'linkat':['linkat'],'symlink':['symlinkat'],'symlinkat':['symlinkat'],
 'chmod':['fchmodat'],'fchmod':['fchmod'],'fchmodat':['fchmodat'],'chown':['fchownat'],'fchown':['fchown'],'lchown':['fchownat'],'fchownat':['fchownat'],
 'utimensat':['utimensat'],'futimens':['utimensat'],'utimes':['utimensat'],'utime':['utimensat'],'futimes':['utimensat'],
 'truncate':['truncate'],'ftruncate':['ftruncate'],'fsync':['fsync'],'fdatasync':['fdatasync'],'sync':['sync'],'syncfs':['syncfs'],
 'mknod':['mknodat'],'mknodat':['mknodat'],'mkfifo':['mknodat'],'mkfifoat':['mknodat'],'umask':['umask'],
 'opendir':['openat','fcntl'],'fdopendir':['fcntl'],'readdir':['getdents64'],'closedir':['close'],'scandir':['getdents64'],'getcwd':['getcwd'],'chdir':['chdir'],'fchdir':['fchdir'],'chroot':['chroot'],
 'dup':['dup'],'dup2':['dup2'],'dup3':['dup3'],'pipe':['pipe2'],'pipe2':['pipe2'],'fcntl':['fcntl'],'ioctl':['ioctl'],'flock':['flock'],'lockf':['fcntl'],
 'poll':['poll','ppoll'],'ppoll':['ppoll'],'select':['pselect6'],'pselect':['pselect6'],'epoll_create':['epoll_create1'],'epoll_wait':['epoll_pwait'],'epoll_ctl':['epoll_ctl'],
 'mmap':['mmap'],'munmap':['munmap'],'mprotect':['mprotect'],'madvise':['madvise'],'mremap':['mremap'],'msync':['msync'],'mlock':['mlock'],'munlock':['munlock'],'mlockall':['mlockall'],'sbrk':['brk'],'brk':['brk'],
 'malloc':['mmap','munmap','brk','madvise','mremap'],'realloc':['mmap','munmap','brk','mremap'],
 'fork':['clone'],'vfork':['clone'],'execve':['execve'],'execv':['execve'],'execvp':['execve'],'execl':['execve'],'execlp':['execve'],'posix_spawn':['clone','execve'],
 'wait':['wait4'],'waitpid':['wait4'],'wait3':['wait4'],'wait4':['wait4'],'waitid':['waitid'],'_exit':['exit_group'],'exit':['exit_group'],'abort':['tkill','rt_sigprocmask','rt_sigaction'],
 'kill':['kill'],'raise':['tkill'],'killpg':['kill'],'signal':['rt_sigaction'],'sigaction':['rt_sigaction'],'sigprocmask':['rt_sigprocmask'],'sigsuspend':['rt_sigsuspend'],'sigpending':['rt_sigpending'],'sigtimedwait':['rt_sigtimedwait'],'sigaltstack':['sigaltstack'],'pause':['pause'],'alarm':['setitimer'],'setitimer':['setitimer'],'getitimer':['getitimer'],
 'getpid':['getpid'],'getppid':['getppid'],'gettid':['gettid'],'getuid':['getuid'],'geteuid':['geteuid'],'getgid':['getgid'],'getegid':['getegid'],'setuid':['setuid'],'setgid':['setgid'],'seteuid':['setresuid'],'setegid':['setresgid'],'setreuid':['setreuid'],'setregid':['setregid'],'setresuid':['setresuid'],'setresgid':['setresgid'],'getresuid':['getresuid'],'getresgid':['getresgid'],
 'getgroups':['getgroups'],'setgroups':['setgroups'],'initgroups':['setgroups'],'setpgid':['setpgid'],'getpgid':['getpgid'],'getpgrp':['getpgid'],'setpgrp':['setpgid'],'setsid':['setsid'],'getsid':['getsid'],'tcgetpgrp':['ioctl'],'tcsetpgrp':['ioctl'],'tcgetattr':['ioctl'],'tcsetattr':['ioctl'],'isatty':['ioctl'],'ttyname':['ioctl','readlinkat'],'openpty':['ioctl','openat'],
 'nanosleep':['nanosleep'],'usleep':['nanosleep'],'sleep':['nanosleep'],'clock_nanosleep':['clock_nanosleep'],'time':['clock_gettime'],'clock_gettime':['clock_gettime'],'clock_getres':['clock_getres'],'clock_settime':['clock_settime'],'gettimeofday':['gettimeofday'],'settimeofday':['settimeofday'],'times':['times'],'adjtimex':['adjtimex'],'clock_adjtime':['clock_adjtime'],
 'getrlimit':['prlimit64'],'setrlimit':['prlimit64'],'prlimit':['prlimit64'],'getrusage':['getrusage'],'getpriority':['getpriority'],'setpriority':['setpriority'],'nice':['setpriority'],'sched_yield':['sched_yield'],'sched_getaffinity':['sched_getaffinity'],'sched_setaffinity':['sched_setaffinity'],'sched_setscheduler':['sched_setscheduler'],'sched_getscheduler':['sched_getscheduler'],'sched_getparam':['sched_getparam'],'sched_get_priority_max':['sched_get_priority_max'],'sched_get_priority_min':['sched_get_priority_min'],
 'uname':['uname'],'gethostname':['uname'],'sethostname':['sethostname'],'setdomainname':['setdomainname'],'sysinfo':['sysinfo'],'getrandom':['getrandom'],'prctl':['prctl'],'reboot':['reboot'],'mount':['mount'],'umount':['umount2'],'umount2':['umount2'],'swapon':['swapon'],'swapoff':['swapoff'],'sethostid':['sethostid'],
 'socket':['socket'],'connect':['connect'],'bind':['bind'],'listen':['listen'],'accept':['accept'],'accept4':['accept4'],'send':['sendto'],'sendto':['sendto'],'recv':['recvfrom'],'recvfrom':['recvfrom'],'sendmsg':['sendmsg'],'recvmsg':['recvmsg'],'setsockopt':['setsockopt'],'getsockopt':['getsockopt'],'getsockname':['getsockname'],'getpeername':['getpeername'],'shutdown':['shutdown'],'socketpair':['socketpair'],
 'sendfile':['sendfile'],'splice':['splice'],'tee':['tee'],'copy_file_range':['copy_file_range'],'posix_fadvise':['fadvise64'],'posix_fallocate':['fallocate'],'fallocate':['fallocate'],'readahead':['readahead'],
 'getxattr':['getxattr'],'lgetxattr':['lgetxattr'],'fgetxattr':['fgetxattr'],'setxattr':['setxattr'],'lsetxattr':['lsetxattr'],'fsetxattr':['fsetxattr'],'listxattr':['listxattr'],'llistxattr':['llistxattr'],'flistxattr':['flistxattr'],'removexattr':['removexattr'],'lremovexattr':['lremovexattr'],
 'inotify_init':['inotify_init1'],'inotify_init1':['inotify_init1'],'inotify_add_watch':['inotify_add_watch'],'unshare':['unshare'],'setns':['setns'],'getcpu':['getcpu'],'pthread_create':['clone','mmap','mprotect','set_tid_address','rt_sigprocmask'],'pthread_kill':['tkill'],'pthread_sigmask':['rt_sigprocmask'],
 'memfd_create':['memfd_create'],'timerfd_create':['timerfd_create'],'eventfd':['eventfd2'],'signalfd':['signalfd4'],'mincore':['mincore'],'timer_create':['timer_create'],'timer_settime':['timer_settime'],'ptrace':['ptrace'],'capget':['capget'],'capset':['capset'],'quotactl':['quotactl'],'syslog':['syslog'],'klogctl':['syslog'],'personality':['personality'],
 'getdents':['getdents64'],'getdents64':['getdents64'],'nftw':['getdents64','newfstatat'],'ftw':['getdents64','newfstatat'],'glob':['getdents64','newfstatat'],'fnmatch':[],'getpwnam':['openat','read','fstat'],'getpwuid':['openat','read','fstat'],'getgrnam':['openat','read','fstat'],'getgrgid':['openat','read','fstat'],
}
SYSCALL_RE = re.compile(r'\b(?:SYS_|__NR_)([a-z0-9_]+)')
CALL_RE = re.compile(r'\b([a-z_][a-z0-9_]*)\s*\(')
def strip(t):
    t = re.sub(r'/\*.*?\*/', ' ', t, flags=re.S); t = re.sub(r'//[^\n]*', ' ', t)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', t)
def calls(path):
    t = strip(open(path, errors='replace').read()); out = set()
    for f in CALL_RE.findall(t):
        for s in M.get(f, []): out.add(s)
    for s in SYSCALL_RE.findall(t): out.add(s)
    return out, set(f for f in CALL_RE.findall(t) if f in M)
def scan(src, hdr):
    subset = set(re.findall(r'X\(([a-z0-9_]+), \d+\)', open(hdr).read().split('AX_LINUX_SYSCALLS(X)')[1].split('AX_NATIVE')[0]))
    common = set(); cfun = set()
    for p in glob.glob(f'{src}/lib/*.c') + [f'{src}/main.c']:
        a, b = calls(p); common |= a; cfun |= b
    sets = {'T1': {}, 'T2': {}, 'PENDING': {}}
    for p in sorted(glob.glob(f'{src}/toys/*/*.c')):
        d = os.path.basename(os.path.dirname(p)); t = open(p, errors='replace').read()
        if d in ('android', 'example'): continue
        a, _ = calls(p); name = os.path.basename(p)[:-2]
        dy = re.search(r'^config\s+[A-Z0-9_]+\n\s+bool[^\n]*\n\s+default y', t, re.M)
        s = 'PENDING' if d == 'pending' else ('T1' if dy else 'T2')
        sets[s][name] = sorted(a)
    def union(s): return set().union(*s.values()) if s else set()
    res = {'common_lib': sorted(common), 'counts': {k: len(v) for k, v in sets.items()}}
    for k in sets:
        u = union(sets[k]) | (common if k == 'T1' else set())
        res[k + '_syscalls'] = sorted(u)
        res[k + '_not_in_subset'] = sorted(u - subset)
        res[k + '_per_syscall_commands'] = {s: sorted(c for c, v in sets[k].items() if s in v) for s in sorted(u - subset)}
    return res


def self_test():
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        def w(rel, s):
            os.makedirs(os.path.dirname(os.path.join(d, rel)), exist_ok=True)
            open(os.path.join(d, rel), 'w').write(s)
        w('main.c', 'int main(void){ return 0; }\n')
        w('lib/helper.c', 'void h(void){ int fd = open("x", 0); close(fd); setxattr("a","b","c",1,0); }\n')
        w('toys/posix/touch.c', 'config TOUCH\n  bool "touch"\n  default y\n*/\nvoid f(void){ utimensat(0, "p", 0, 0); read(0,0,0); }\n')
        w('toys/other/rare.c', 'config RARE\n  bool "rare"\n  default n\n*/\nvoid f(void){ syscall(SYS_tkill, 1, 2); /* unlink("ignored") */ }\n')
        w('toys/pending/pend.c', 'config PEND\n  bool "pend"\n  default y\n*/\nvoid f(void){ socket(1,2,3); }\n')
        h = os.path.join(d, 'syscall.h')
        open(h, 'w').write('#define AX_LINUX_SYSCALLS(X) \\\n X(read, 0) \\\n X(openat, 257) \\\n X(close, 3)\n#define AX_NATIVE_SYSCALLS(X)\n')
        r = scan(d, h)
        checks = [
            (r['counts'] == {'T1': 1, 'T2': 1, 'PENDING': 1}, 'set counts %r' % r['counts']),
            (r['T1_per_syscall_commands'].get('utimensat') == ['touch'], 'utimensat flagged for touch'),
            ('read' not in r['T1_not_in_subset'], 'read is in the fixture subset'),
            (r['T2_per_syscall_commands'].get('tkill') == ['rare'], 'SYS_tkill flagged for T2 command rare'),
            ('unlinkat' not in r['T2_syscalls'], 'call inside a comment ignored'),
            (r['T1_per_syscall_commands'].get('setxattr') == [], 'lib-only syscall has no direct commands'),
            ('openat' in r['common_lib'] and 'openat' not in r['T1_not_in_subset'], 'common helper open() maps to openat, in subset'),
            (r['PENDING_per_syscall_commands'].get('socket') == ['pend'], 'pending set separate'),
        ]
    bad = [m for ok, m in checks if not ok]
    for ok, m in checks: print(('PASS ' if ok else 'FAIL ') + m)
    return 1 if bad else 0

if __name__ == '__main__':
    if sys.argv[1:] == ['--self-test']: sys.exit(self_test())
    if len(sys.argv) != 3: sys.exit(__doc__)
    json.dump(scan(sys.argv[1], sys.argv[2]), sys.stdout, indent=1)
