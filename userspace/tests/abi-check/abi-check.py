#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare kernel/include/ax/syscall.h against the host's Linux x86-64 headers.
Output follows the AXV-TEST format (docs/DECISIONS.md). Exit 0 only if all cases pass.
Usage: abi-check.py [path/to/syscall.h]"""
import re, sys, os

root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
hdr = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "kernel/include/ax/syscall.h")
UNISTD = "/usr/include/asm/unistd_64.h"
ERRNO = ["/usr/include/asm-generic/errno-base.h", "/usr/include/asm-generic/errno.h"]

res = []
def case(name, ok, detail=""):
    res.append(ok)
    print(f"AXV-TEST {'PASS' if ok else 'FAIL'} abi.{name}" + (f" # {detail}" if detail and not ok else ""))

def read(p):
    with open(p) as f: return f.read()

for p in [hdr, UNISTD] + ERRNO:
    if not os.path.exists(p):
        print(f"AXV-TEST BEGIN abi\nAXV-TEST SKIP abi.setup # missing {p}\nAXV-TEST END abi pass=0 fail=0 skip=1")
        sys.exit(2)

text = read(hdr).replace("\\\n", " ")
def xlist(macro):
    m = re.search(r"#define\s+" + macro + r"\(X\)(.*?)(?=\n\s*\n|\n#|\nenum)", text, re.S)
    return re.findall(r"X\((\w+),\s*(\d+)\)", m.group(1)) if m else []

sysc = [(n, int(v)) for n, v in xlist("AX_LINUX_SYSCALLS")]
errs = [(n, int(v)) for n, v in xlist("AX_ERRNOS")]
native = xlist("AX_NATIVE_SYSCALLS")

linux_nr = {m[0]: int(m[1]) for m in re.findall(r"#define __NR_(\w+)\s+(\d+)", read(UNISTD))}
linux_err = {}
for p in ERRNO:
    for n, v in re.findall(r"#define\s+(E[A-Z0-9]+)\s+(\d+)", read(p)):
        linux_err[n] = int(v)

print("AXV-TEST BEGIN abi")
case("parse_syscalls", len(sysc) > 0, "no syscalls parsed")
case("parse_errnos", len(errs) > 0, "no errnos parsed")
bad = [(n, v, linux_nr.get(n)) for n, v in sysc if linux_nr.get(n) != v]
case("syscall_numbers_match_linux", not bad, f"mismatches (name, ours, linux): {bad}")
names = [n for n, _ in sysc]; nums = [v for _, v in sysc]
case("syscall_names_unique", len(set(names)) == len(names), "duplicate names")
case("syscall_numbers_unique", len(set(nums)) == len(nums), "duplicate numbers")
case("syscalls_in_linux_range", all(0 <= v <= 511 for v in nums), "number outside 0..511")
case("native_range_clear_of_linux", all(4096 <= int(v) <= 8191 for _, v in native), "native number outside 4096..8191")
badE = [(n, v, linux_err.get("" + n)) for n, v in errs if linux_err.get(n) != v]
case("errno_values_match_linux", not badE, f"mismatches (name, ours, linux): {badE}")
missing = sorted(set(linux_err) - {"EWOULDBLOCK", "EDEADLOCK"} - {n for n, _ in errs})
case("errno_coverage_complete", not missing, f"missing: {missing}")
macros = {n: int(v) for n, v in re.findall(r"^#define\s+AX_(E[A-Z0-9]+)\s+(\d+)\s*$", read(hdr), re.M)}
badM = [(n, v, macros.get(n)) for n, v in errs if macros.get(n) != v]
case("errno_macros_match_table", not badM, f"AX_E* #define vs AX_ERRNOS mismatches: {badM}")
case("errno_below_max", all(v <= 4095 for _, v in errs), "errno above 4095")
case("required_musl_startup_syscalls", all(n in names for n in
     ["arch_prctl", "set_tid_address", "brk", "mmap", "exit_group", "write", "execve", "wait4", "clone", "fork", "reboot", "rt_sigsuspend"]),
     "missing core syscall")
# Kernel-internal restart codes (kernel/include/ax/errno_internal.h): must not collide with any real errno,
# must be above every Linux errno (host max) and below the AX_MAX_ERRNO boundary, and must not appear in the
# user-visible headers.
ei = os.path.join(os.path.dirname(hdr), "errno_internal.h")
if os.path.exists(ei):
    etext = read(ei)
    restart = {n: int(v) for n, v in re.findall(r"#define\s+AX_(ERESTART\w+)\s+(\d+)", etext)}
    maxerr = max(linux_err.values())
    ours = {v for _, v in errs}
    case("restart_codes_parsed", len(restart) == 4, f"parsed {restart}")
    case("restart_codes_above_all_errnos", all(v > maxerr for v in restart.values()), f"errno max {maxerr}, restart {restart}")
    case("restart_codes_no_collision", not (set(restart.values()) & (ours | set(linux_err.values()))), "collides with a real errno")
    case("restart_codes_below_max_errno", all(v <= 4095 for v in restart.values()), "above AX_MAX_ERRNO")
    case("restart_codes_not_in_user_headers",
         not re.search(r"ERESTART(SYS|NOINTR|NOHAND|_RESTARTBLOCK)", text + read(os.path.join(os.path.dirname(hdr), "abi_types.h"))),
         "internal restart code appears in syscall.h or abi_types.h")
else:
    case("restart_codes_parsed", False, f"missing {ei}")

# mount / umount / statvfs flag values, compared by name against the host header text.
def defs(path, pat):
    out = {}
    if os.path.exists(path):
        for n, v in re.findall(pat, read(path), re.M):
            try: out[n] = int(eval(v.replace("<<", "<<")))
            except Exception: pass
    return out
htext = read(os.path.join(os.path.dirname(hdr), "abi_types.h"))
ax_ms = {n: int(v) for n, v in re.findall(r"^#define AX_MS_(\w+)\s+(\d+)\s*$", htext, re.M)}
ax_st = {n: int(v) for n, v in re.findall(r"^#define AX_ST_(\w+)\s+(\d+)\s*$", htext, re.M)}
ax_mnt = {n: int(v) for n, v in re.findall(r"^#define AX_((?:MNT|UMOUNT)_\w+)\s+(\d+)\s*$", htext, re.M)}
lin_ms = defs("/usr/include/linux/mount.h", r"^#define\s+MS_(\w+)\s+\(?([0-9<() ]+?)\)?\s*(?:/\*.*)?$")
case("ms_flags_present", len(ax_ms) == 17 and len(ax_mnt) == 4 and len(ax_st) == 13, f"MS {len(ax_ms)} MNT {len(ax_mnt)} ST {len(ax_st)}")
case("ms_flags_match_linux_mount_h", all(lin_ms.get(n) == v for n, v in ax_ms.items()),
     f"mismatches (name, ours, linux): {[(n, v, lin_ms.get(n)) for n, v in ax_ms.items() if lin_ms.get(n) != v]}")
st_host = {n: int(v) for n, v in re.findall(r"^\s*ST_(\w+)\s*=\s*(\d+)", read("/usr/include/bits/statvfs.h"), re.M)} if os.path.exists("/usr/include/bits/statvfs.h") else {}
case("st_flags_match_glibc_statvfs_h", all(st_host.get(n) == v for n, v in ax_st.items()),
     f"mismatches: {[(n, v, st_host.get(n)) for n, v in ax_st.items() if st_host.get(n) != v]}")
mnt_host = {("UMOUNT_NOFOLLOW" if n == "UMOUNT_NOFOLLOW" else n): int(v) for n, v in re.findall(r"^\s*((?:MNT|UMOUNT)_\w+)\s*=\s*(\d+)", read("/usr/include/sys/mount.h"), re.M)}
case("umount_flags_match_glibc_mount_h", all(mnt_host.get(n) == v for n, v in ax_mnt.items()),
     f"mismatches: {[(n, v, mnt_host.get(n)) for n, v in ax_mnt.items() if mnt_host.get(n) != v]}")
case("ms_mnt_flags_single_bits_unique", all(v & (v - 1) == 0 and v > 0 for v in list(ax_ms.values()) + list(ax_mnt.values())) and
     len(set(ax_ms.values())) == len(ax_ms) and len(set(ax_mnt.values())) == len(ax_mnt), "not single-bit or duplicate")

# ioctl request encodings, recomputed independently of any header (asm-generic: dir<<30 | size<<16 | type<<8 | nr).
def ioc(d, t, nr, size): return (d << 30) | (size << 16) | (ord(t) << 8) | nr
IOC_R, IOC_W = 2, 1
want_ioctl = {"FAT_IOCTL_GET_ATTRIBUTES": ioc(IOC_R, "r", 0x10, 4), "FAT_IOCTL_SET_ATTRIBUTES": ioc(IOC_W, "r", 0x11, 4),
              "FS_IOC_GETFLAGS": ioc(IOC_R, "f", 1, 8), "FS_IOC_SETFLAGS": ioc(IOC_W, "f", 2, 8)}
got_ioctl = {n: int(v, 0) for n, v in re.findall(r"^#define AX_((?:FAT_IOCTL|FS_IOC)_\w+)\s+(0x[0-9A-Fa-f]+)", htext, re.M)}
case("fat_fs_ioctls_match_encoding", got_ioctl == want_ioctl, f"ours {got_ioctl} want {want_ioctl}")
fat_attr = {n: int(v, 0) for n, v in re.findall(r"^#define AX_FAT_ATTR_(\w+)\s+(0x[0-9A-Fa-f]+)", htext, re.M)}
host_attr = {n: int(v) for n, v in re.findall(r"^#define\s+ATTR_(RO|HIDDEN|SYS|VOLUME|DIR|ARCH)\s+(\d+)", read("/usr/include/linux/msdos_fs.h"), re.M)} if os.path.exists("/usr/include/linux/msdos_fs.h") else {}
case("fat_attr_bits_match_msdos_fs_h", len(fat_attr) == 6 and fat_attr == host_attr, f"ours {fat_attr} host {host_attr}")

# poll / clock / getrandom / rusage / mmap constants, compared by name against the host header text.
def hostdefs(path, prefix):
    out = {}
    if os.path.exists(path):
        for n, v in re.findall(r"^#define\s+(" + prefix + r"\w*)\s+\(?\s*(-?(?:0x[0-9A-Fa-f]+|\d+))\s*\)?", read(path), re.M):
            out[n] = int(v, 0)
    return out
def ours(prefix):
    return {n: int(v, 0) for n, v in re.findall(r"^#define AX_(" + prefix + r"\w*)\s+\(?(-?(?:0x[0-9A-Fa-f]+|\d+))\)?\s*$", htext, re.M)}
for name, prefix, path, expect in [("poll", "POLL", "/usr/include/asm-generic/poll.h", 11),
                                    ("clock", "CLOCK_", "/usr/include/linux/time.h", 8),
                                    ("grnd", "GRND_", "/usr/include/linux/random.h", 3),
                                    ("rusage", "RUSAGE_", "/usr/include/linux/resource.h", 3),
                                    ("map_fixed_noreplace", "MAP_FIXED_NOREPLACE", "/usr/include/asm-generic/mman-common.h", 1)]:
    o, h = ours(prefix), hostdefs(path, prefix)
    bad = [(n, v, h.get(n)) for n, v in o.items() if h.get(n) != v]
    case(f"{name}_constants_match_host", len(o) == expect and not bad, f"ours {len(o)} (want {expect}); mismatches (name, ours, host): {bad}")

# madvise / mremap / msync constants by name against host header text, and the AX_MS_ vs AX_MSYNC_ naming trap.
for name, prefix, path, expect in [("madv", "MADV_", "/usr/include/asm-generic/mman-common.h", 17),
                                    ("mremap", "MREMAP_", "/usr/include/linux/mman.h", 3)]:
    o, h = ours(prefix), hostdefs(path, prefix)
    bad = [(n, v, h.get(n)) for n, v in o.items() if h.get(n) != v]
    case(f"{name}_constants_match_host", len(o) == expect and not bad, f"ours {len(o)} (want {expect}); mismatches (name, ours, host): {bad}")
msync_ours = {n: int(v, 0) for n, v in re.findall(r"^#define AX_MSYNC_(\w+)\s+(\d+)\s*$", htext, re.M)}
msync_host = {n: v for n, v in hostdefs("/usr/include/asm-generic/mman-common.h", "MS_").items() if n in ("MS_ASYNC", "MS_INVALIDATE", "MS_SYNC")}
badS = [(n, v, msync_host.get("MS_" + n)) for n, v in msync_ours.items() if msync_host.get("MS_" + n) != v]
case("msync_constants_match_host", set(msync_ours) == {"ASYNC", "INVALIDATE", "SYNC"} and not badS, f"ours {msync_ours}; mismatches {badS}")
ms_names = set(re.findall(r"^#define AX_MS_(\w+)", htext, re.M))
case("ms_msync_prefixes_not_confused",
     ms_names.isdisjoint({"ASYNC", "INVALIDATE", "SYNC"}) and ms_names.isdisjoint(msync_ours) and
     len(ms_names) == 17 and "RDONLY" in ms_names and not re.search(r"^#define AX_MS_(ASYNC|INVALIDATE|SYNC)\b", htext, re.M),
     f"AX_MS_* names must be the 17 mount flags and never ASYNC/INVALIDATE/SYNC; got {sorted(ms_names)}")

# tty ioctls added later: FIONBIO/FIOCLEX/FIONCLEX by name vs asm-generic/ioctls.h; TCGETS2 family recomputed from
# the ioctl encoding with sizeof(struct termios2) = 4*4 + 1 + 19 + 4 + 4 = 44.
fio_host = hostdefs("/usr/include/asm-generic/ioctls.h", "FIO")
fio_ours = ours("FIO")
case("fio_ioctls_match_host", set(fio_ours) == {"FIONREAD", "FIONBIO", "FIONCLEX", "FIOCLEX"} and all(fio_host.get(n) == v for n, v in fio_ours.items()),
     f"ours {fio_ours} host {fio_host}")
T2 = 4 * 4 + 1 + 19 + 4 + 4
want2 = {"TCGETS2": ioc(IOC_R, "T", 0x2A, T2), "TCSETS2": ioc(IOC_W, "T", 0x2B, T2),
         "TCSETSW2": ioc(IOC_W, "T", 0x2C, T2), "TCSETSF2": ioc(IOC_W, "T", 0x2D, T2)}
got2 = {n: int(v, 0) for n, v in re.findall(r"^#define AX_(TCGETS2|TCSETS2|TCSETSW2|TCSETSF2)\s+(0x[0-9A-Fa-f]+)", htext, re.M)}
case("termios2_ioctls_match_encoding", T2 == 44 and got2 == want2, f"ours {got2} want {want2}")

# tkill/tgkill (musl raise/abort/pthread_kill) and the entry count stated in docs/SYSCALL-ABI.md.
case("tkill_tgkill_gettid_numbered", all(dict(sysc).get(n) == v for n, v in (("tkill", 200), ("tgkill", 234), ("gettid", 186))),
     "tkill 200 / tgkill 234 / gettid 186 must be in the subset")
doc = os.path.join(root, "docs/SYSCALL-ABI.md")
m = re.search(r"\((\d+) now", read(doc)) if os.path.exists(doc) else None
case("doc_entry_count_matches_header", bool(m) and int(m.group(1)) == len(sysc), f"docs/SYSCALL-ABI.md says {m.group(1) if m else None}, header has {len(sysc)}")

# *at flags (vs linux/fcntl.h text) and dirent d_type (vs glibc dirent.h enum text).
AT_NAMES = {"AT_SYMLINK_NOFOLLOW", "AT_SYMLINK_FOLLOW", "AT_NO_AUTOMOUNT", "AT_EMPTY_PATH", "AT_EACCESS", "AT_REMOVEDIR"}
at_ours = {n: v for n, v in ours("AT_").items() if n in AT_NAMES}
at_host = {n: v for n, v in hostdefs("/usr/include/linux/fcntl.h", "AT_").items() if n in AT_NAMES}
case("at_flags_match_host", set(at_ours) == AT_NAMES and at_ours == {n: at_host.get(n) for n in AT_NAMES}, f"ours {at_ours} host {at_host}")
dt_ours = {n: int(v) for n, v in re.findall(r"^#define AX_DT_(\w+)\s+(\d+)\s*$", htext, re.M)}
dt_host = {n: int(v) for n, v in re.findall(r"^\s*DT_(\w+)\s*=\s*(\d+)", read("/usr/include/dirent.h"), re.M)} if os.path.exists("/usr/include/dirent.h") else {}
case("dt_types_match_glibc_dirent_h", len(dt_ours) == 9 and dt_ours == dt_host, f"ours {dt_ours} host {dt_host}")

# futex / arch_prctl / flock / sigaltstack / rlimit constants by name against the host header text.
def hostdefs2(paths, prefix):
    out = {}
    for path in paths:
        if os.path.exists(path):
            for n, v in re.findall(r"^#\s*define\s+(" + prefix + r"\w*)\s+\(?\s*(-?(?:0x[0-9A-Fa-f]+|\d+))\s*\)?\s*(?:/\*.*)?$", read(path), re.M):
                out[n] = int(v, 0)
    return out
for name, prefix, paths, expect in [
        ("futex", "FUTEX_", ["/usr/include/linux/futex.h"], 4),
        ("arch_prctl", "ARCH_", ["/usr/include/asm/prctl.h"], 4),
        ("flock", "LOCK_", ["/usr/include/asm-generic/fcntl.h"], 4),
        ("sigaltstack", "SS_", ["/usr/include/linux/signal.h"], 2),
        ("rlimit", "RLIMIT_", ["/usr/include/asm-generic/resource.h"], 16)]:
    o, h = ours(prefix), hostdefs2(paths, prefix)
    want = {"futex": {"WAIT", "WAKE", "PRIVATE_FLAG", "CLOCK_REALTIME"}}.get(name)
    bad = [(n, v, h.get(prefix + n)) for n, v in o.items() if h.get(prefix + n) != v] if False else [(n, v, h.get(n)) for n, v in o.items() if h.get(n) != v]
    case(f"{name}_constants_match_host", len(o) == expect and not bad, f"ours {len(o)} (want {expect}); mismatches (name, ours, host): {bad}")
mss = ours("MINSIGSTKSZ")
case("minsigstksz_matches_host", mss == hostdefs2(["/usr/include/asm/signal.h"], "MINSIGSTKSZ") and len(mss) == 1, f"ours {mss}")
rinf = re.search(r"^#define AX_RLIM_INFINITY\s+\(~0ULL\)\s*$", htext, re.M)
case("rlim_infinity_is_all_ones", bool(rinf) and "(~0UL)" in read("/usr/include/asm-generic/resource.h"), "AX_RLIM_INFINITY must be (~0ULL) like the kernel's (~0UL)")
case("rlimit_names_complete", {n[7:] for n in ours("RLIMIT_")} == {"CPU", "FSIZE", "DATA", "STACK", "CORE", "RSS", "NPROC", "NOFILE", "MEMLOCK", "AS", "LOCKS", "SIGPENDING", "MSGQUEUE", "NICE", "RTPRIO", "RTTIME"}, "all 16 RLIMIT_* names")

# L10's names: explicit lists compared by name and value with the host header text (kernel uapi; fcntl also glibc's bits).
for name, nl, paths in [
        ("clone_flags", ["CLONE_VM", "CLONE_FS", "CLONE_FILES", "CLONE_SIGHAND", "CLONE_THREAD", "CLONE_SETTLS", "CLONE_PARENT_SETTID", "CLONE_CHILD_CLEARTID", "CLONE_CHILD_SETTID"], ["/usr/include/linux/sched.h"]),
        ("fcntl_cmds", ["F_DUPFD", "F_GETFD", "F_SETFD", "F_GETFL", "F_SETFL", "FD_CLOEXEC"], ["/usr/include/asm-generic/fcntl.h"]),
        ("fcntl_dupfd_cloexec", ["F_DUPFD_CLOEXEC"], ["/usr/include/bits/fcntl-linux.h"]),
        ("map_more_flags", ["MAP_GROWSDOWN", "MAP_NORESERVE", "MAP_POPULATE", "MAP_STACK"], ["/usr/include/asm-generic/mman.h", "/usr/include/asm-generic/mman-common.h"]),
        ("timer_abstime", ["TIMER_ABSTIME"], ["/usr/include/linux/time.h"]),
        ("access_modes", ["R_OK", "W_OK", "X_OK", "F_OK"], ["/usr/include/unistd.h"])]:
    h = hostdefs2(paths, "(?:" + "|".join(nl) + ")")
    o = {n: v for n, v in ours("(?:" + "|".join(nl) + ")").items() if n in nl}
    case(f"{name}_match_host", set(o) == set(nl) and all(h.get(n) == o[n] for n in nl), f"ours {o} host {h}")

# W05 interactive dash trace (docs/SHELL-DECISION.md on agent/L05-W05 5380f04): every syscall must be in the subset.
TRACE = ("arch_prctl brk chdir close dup2 execve exit_group fcntl fork getcwd getdents64 geteuid getpgid getpid "
         "getppid ioctl kill mmap munmap open pipe read rt_sigaction rt_sigprocmask rt_sigreturn rt_sigsuspend "
         "set_tid_address setpgid stat vfork wait4 write").split()
miss = [n for n in TRACE if n not in names]
case("w05_interactive_trace_covered", len(TRACE) == 32 and not miss, f"missing from subset: {miss}")
p = sum(res); f = len(res) - p
print(f"AXV-TEST END abi pass={p} fail={f} skip=0")
sys.exit(1 if f else 0)
