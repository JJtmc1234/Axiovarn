/* SPDX-License-Identifier: MIT */
/* axps: list processes through native syscall ax_procinfo (4096). MIT.
 * Original Axiovarn code (L05-W06). Spec: docs/SYSCALL-ABI.md, struct in
 * kernel/include/ax/abi_types.h. The kernel side does not exist yet.
 *
 * Output: "  PID  PPID S COMM", one line per process, ascending pid.
 * Exit: 0 ok, 1 kernel call failed, 2 malformed record from the kernel.
 * ENOSYS prints "axps: ax_procinfo not implemented by this kernel" and exits 1.
 *
 * Build, real:     clang --target=x86_64-unknown-linux-musl -static ... (see build rule)
 * Build, host test: cc -DAXPS_HOSTTEST -Ikernel/include axps.c   (MOCK kernel, AXV-TEST markers)
 */
#define _DEFAULT_SOURCE 1
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <ax/abi_types.h>

#define AX_SYS_procinfo 4096
#define NEED_REC 80           /* we read every v1 field, so require at least 80 bytes */

/* fetch(after_pid, buf, bytes): number of records, or -errno. */
typedef long (*fetch_fn)(uint32_t, void *, uint64_t);

static const char state_ch[] = { 'R', 'S', 'T', 'Z' };

/* Walk the whole process list. Returns 0, or 1/2 as documented above. */
static int axps_run(fetch_fn fetch, FILE *out, FILE *err)
{
    _Alignas(8) unsigned char buf[80 * 32];
    uint32_t after = 0;

    fprintf(out, "%5s %5s S COMM\n", "PID", "PPID");
    for (;;) {
        long n = fetch(after, buf, sizeof buf);
        if (n == -ENOSYS) { fputs("axps: ax_procinfo not implemented by this kernel\n", err); return 1; }
        if (n < 0) { fprintf(err, "axps: ax_procinfo failed, errno %ld\n", -n); return 1; }
        if (n == 0) return 0;
        size_t off = 0;
        for (long i = 0; i < n; i++) {
            struct ax_procinfo r;
            uint32_t sz;
            if (off + 4 > sizeof buf) { fputs("axps: record overruns buffer\n", err); return 2; }
            memcpy(&sz, buf + off, 4);
            /* advance by the kernel's size, not ours, so appended fields are harmless */
            if (sz < NEED_REC || (sz & 7) || off + sz > sizeof buf) {
                fprintf(err, "axps: bad record size %u\n", sz); return 2;
            }
            memcpy(&r, buf + off, sizeof r);
            if (r.pid <= after) { fputs("axps: pids not ascending\n", err); return 2; }
            char comm[17]; memcpy(comm, r.comm, 16); comm[16] = 0;
            fprintf(out, "%5u %5u %c %s\n", r.pid, r.ppid, r.state < 4 ? state_ch[r.state] : '?', comm);
            after = r.pid;
            off += sz;
        }
    }
}

#ifndef AXPS_HOSTTEST
#include <unistd.h>
#include <sys/syscall.h>
static long real_fetch(uint32_t after, void *buf, uint64_t bytes)
{
    long r = syscall(AX_SYS_procinfo, (unsigned long)after, buf, (unsigned long)bytes, 0UL);
    return r < 0 ? -(long)errno : r;
}
int main(void) { return axps_run(real_fetch, stdout, stderr); }

#else /* ---- host test against a MOCK of the kernel; proves axps logic only ---- */
#include <unistd.h>
static int fails, passes;
#define CHECK(name, cond) do { if (cond) { passes++; printf("AXV-TEST PASS axps.%s\n", name); } \
                               else { fails++; printf("AXV-TEST FAIL axps.%s\n", name); } } while (0)

static struct ax_procinfo mock_db[200];
static int mock_n, mock_calls, mock_mode;      /* mode 1: ENOSYS, 2: bad size, 3: size 96 records */
static long mock_fetch(uint32_t after, void *buf, uint64_t bytes)
{
    mock_calls++;
    if (mock_mode == 1) return -ENOSYS;
    size_t rs = mock_mode == 3 ? 96 : sizeof(struct ax_procinfo), off = 0;
    long n = 0;
    for (int i = 0; i < mock_n; i++) {
        if (mock_db[i].pid <= after) continue;
        if (off + rs > bytes) break;
        struct ax_procinfo r = mock_db[i];
        r.size = mock_mode == 2 ? 12 : (uint32_t)rs;
        memset((char *)buf + off, 0, rs);
        memcpy((char *)buf + off, &r, sizeof r);
        off += rs; n++;
    }
    return n;
}
static void mk(int i, uint32_t pid, uint32_t ppid, uint32_t st, const char *c)
{
    memset(&mock_db[i], 0, sizeof mock_db[i]);
    mock_db[i].pid = pid; mock_db[i].ppid = ppid; mock_db[i].state = st;
    strncpy(mock_db[i].comm, c, 16);
}
static char *slurp(FILE *f)
{
    static char b[1 << 16]; long n; rewind(f); n = (long)fread(b, 1, sizeof b - 1, f); b[n] = 0; return b;
}
int main(void)
{
    FILE *o = tmpfile(), *e = tmpfile();
    printf("AXV-TEST BEGIN axps (MOCK kernel, host)\n");
    CHECK("struct_size_80", sizeof(struct ax_procinfo) == 80);

    mk(0, 1, 0, 1, "init"); mk(1, 5, 1, 0, "sh"); mk(2, 9, 5, 3, "a-very-long-process-name");
    mock_n = 3; mock_calls = 0; mock_mode = 0;
    int rc = axps_run(mock_fetch, o, e);
    char *s = slurp(o);
    CHECK("basic_rc0", rc == 0);
    CHECK("basic_lines", strstr(s, "    1     0 S init\n") && strstr(s, "    5     1 R sh\n") && strstr(s, "    9     5 Z a-very-long-proc\n"));
    CHECK("comm_truncated_at_16", !strstr(s, "a-very-long-process"));

    /* more records than one buffer holds (32): forces the cursor loop */
    rewind(o); (void)!ftruncate(fileno(o), 0);
    mock_n = 100; for (int i = 0; i < 100; i++) mk(i, 10 + 3 * i, 1, 0, "p");
    mock_calls = 0; rc = axps_run(mock_fetch, o, e); s = slurp(o);
    int lines = 0; for (char *p = s; *p; p++) lines += *p == '\n';
    CHECK("cursor_loop_all_100", rc == 0 && lines == 101);          /* header + 100 */
    CHECK("cursor_loop_multiple_calls", mock_calls >= 4);            /* 32/call + final 0 */
    CHECK("cursor_last_pid_printed", strstr(s, "  307     1 R p\n") != NULL);

    rewind(o); (void)!ftruncate(fileno(o), 0); rewind(e); (void)!ftruncate(fileno(e), 0);
    mock_mode = 1; rc = axps_run(mock_fetch, o, e);
    CHECK("enosys_rc1", rc == 1);
    CHECK("enosys_message", strstr(slurp(e), "not implemented") != NULL);

    rewind(o); (void)!ftruncate(fileno(o), 0); rewind(e); (void)!ftruncate(fileno(e), 0);
    mock_mode = 2; rc = axps_run(mock_fetch, o, e);
    CHECK("bad_size_rc2", rc == 2);

    rewind(o); (void)!ftruncate(fileno(o), 0);
    mk(0, 1, 0, 1, "init"); mk(1, 5, 1, 0, "sh"); mk(2, 9, 5, 3, "a-very-long-process-name");
    mock_mode = 3; mock_n = 3; rc = axps_run(mock_fetch, o, e); s = slurp(o);
    CHECK("larger_record_advance_by_size", rc == 0 && strstr(s, "    9     5 Z a-very-long-proc\n"));

    printf("AXV-TEST END axps pass=%d fail=%d skip=0\n", passes, fails);
    return fails != 0;
}
#endif
