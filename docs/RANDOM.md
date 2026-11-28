<!-- SPDX-License-Identifier: MIT -->
# Kernel randomness (T020): status, QEMU limits, evidence

Owner of this file: L16-W05. Code owners: W01 entropy_hw.c, W02 random.c, W03 random_boot.c (see agents/L16/T020-PLAN.md).
Status: DRAFT skeleton. Nothing below is claimed as working until its evidence label says so.

## Evidence labels
- **host-tested**: ran on the host (tests/host/random/ by W04, tests/boot/random_judge_test.sh). Says nothing about a booted kernel.
- **run in QEMU with a log**: the AX_BOOT_TEST kernel booted in QEMU and the serial log is kept. Names the log.
- **not run**: written, never executed. Treat as unverified.

## Decision for JJ: trust the hypervisor's RDRAND/RDSEED?
**Who decided what:** L16 chose the current default (TRUST_HV). Archie accepted it. JJ has not decided. This section asks JJ to confirm or change it.

**The default today.** `AX_ENTHW_POLICY_DEFAULT` is a compile-time option, default `TRUST_HV` (like Linux's trust-CPU default). `STRICT` is available (`-DAX_ENTHW_POLICY_DEFAULT=AX_ENTHW_POLICY_STRICT`). Credits per input byte: RDSEED 8 bits, RDRAND 4 bits (a haircut, it is DRBG output), TSC jitter 1 bit and 0 under any hypervisor. The seeded threshold is 256 credited bits.

**What this means.** Under KVM the `seeded` state rests on trusting the host's RDSEED, which crediting at 8 bits per byte assumes delivers full entropy. The guest cannot verify that, not the host CPU, not the hypervisor. Under TCG `-cpu max` the emulated RDRAND/RDSEED draw from the host, so `seeded` there means we trust the host's entropy. It is a policy choice, not a measurement. Nothing in the tests shows the output is random (see "Evidence so far").

**Consequence of each choice** (from entropy_hw.h and random.h; the STRICT build has not been run by me):
- **TRUST_HV (current):** QEMU tests under KVM and TCG `-cpu max` reach `seeded`, so `rng_get_bytes` and `ax_rng_getrandom` return bytes and the in-kernel suite runs its seeded cases. The price is the trust assumption above. Only `-cpu qemu64` stays `unseeded`.
- **STRICT:** every source is credited 0 under a hypervisor, so every QEMU test stays below `seeded`. Then `rng_get_bytes` returns -1 and `ax_rng_getrandom` returns `-AX_EAGAIN` unless the caller passes `AX_RNG_INSECURE`, whose bytes are not cryptographically secure. The in-kernel seeded cases print SKIP. `tests/boot/random.sh` as written requires `seeded` when the mask shows RDRAND/RDSEED worked, so it would FAIL under STRICT. **If STRICT becomes the default, `random.sh` needs an expected-state change** (under a hypervisor it would have to expect not-seeded whatever the mask says) and its host test cases need the same change. Anything else needing random bytes in a QEMU test (for example AT_RANDOM, per the header) would not get secure bytes. On real hardware without a hypervisor, STRICT would still credit RDSEED and RDRAND. That is untested.

**What JJ has to decide:**
1. Keep TRUST_HV as the default, or make STRICT the default.
2. If STRICT, whether test builds may still use TRUST_HV so QEMU tests can reach `seeded`. This is possible because the option is compile-time. A release kernel and a test kernel would then behave differently.
3. Whether the 8 / 4 / 1 bit credits are acceptable, or should be lowered. This affects how many bytes are needed to reach 256 bits, not whether trust is needed.
No hardware outside QEMU has been tested, so nothing here covers a real machine.

## Interface (frozen by L16)
`rng_init`, `rng_add_entropy`, `rng_get_bytes` (negative return until seeded), `rng_seed_state`, `rng_hw_source_mask`. Header: kernel/include/ax/random.h.

## Core design (W02, commit 4c2132d8 on agent/L16-W02-T020; read from random.h and random.c)
- Seed states: 0 `unseeded` (no credited entropy), 1 `weak` (1 to 255 credited bits), 2 `seeded` (256 or more credited bits, `RNG_SEED_BITS`). `rng_get_bytes` returns -1 (`RNG_ERR_NOTSEEDED`) until state 2.
- Credit is capped at 8 bits per input byte. Credit is the caller's claim; the core never verifies it. So a `seeded` state is only as honest as the sources that credited it.
- Pool: BLAKE2s-256 chain. Output: ChaCha20 with fast key erasure. A reseed happens at 256 fresh credited bits (`RNG_RESEED_BITS`).
- No locking in the core. Callers must run with interrupts off or on one CPU. Define `RNG_LOCK(flags)` and `RNG_UNLOCK(flags)` before including random.h to hook one in. The default is a no-op, valid for early boot only.
- `rng_init()` takes no lock and is early-boot only (it resets the state to unseeded). If it is ever called after SMP is up, the caller must serialize it against all other `rng_*` calls. (Comment added in random.h at 9e40c7c9, a comment-only change on top of 4c2132d8.)
- Evidence: host-tested by W02 only, no QEMU run by W02. I have not rerun those host tests.

## `ax_rng_getrandom(buf, n, flags)` (W02, commit b2d30b6a on agent/L16-W02-T020; read from random.h)
Flags: `AX_RNG_NONBLOCK` 1, `AX_RNG_RANDOM` 2, `AX_RNG_INSECURE` 4. Maximum `n` is 256.
- Seeded: fills `buf` and returns `n`.
- Unseeded with `AX_RNG_INSECURE`: returns `n`, **but the bytes are NOT cryptographically secure**. They are a hash of the pool plus a counter and are predictable if little or no entropy was added.
- Unseeded without `AX_RNG_INSECURE`: `-AX_EAGAIN`, whether or not `NONBLOCK` is set, because blocking is not implemented yet (no waitqueue; it waits on L05/W08/W09's block_intr).
- `n > 256` (or NULL `buf` with `n > 0`): `-AX_EINVAL`. `AX_RNG_RANDOM` is accepted and ignored (one pool).
- **Evidence: host-tested only (by W02). It is not exercised by the in-kernel suite and was not run in QEMU by me.** My trial tree has W02 9e40c7c9, which predates b2d30b6a, and W03's suite never calls `ax_rng_getrandom`. A final QA run on the delivery branch (W15) is planned; until its result is recorded here, treat the QEMU behaviour of this function as unverified.
- Under TCG `-cpu qemu64` no hardware source is usable, so there only the `INSECURE` path returns bytes; do not use it for anything that needs secrecy.

## How seed state is reported
Seed state is one of `unseeded` (0), `weak` (1), `seeded` (2), from `rng_seed_state()`.
At boot the kernel prints exactly one line:

    random: seed_state=<unseeded|weak|seeded> sources=0x<hex>

`sources` is `rng_hw_source_mask()`, printed as the full mask: bit 8 RDRAND, bit 9 RDSEED, bit 10 TSC jitter (W01 layout). The line comes after the banner `Axiovarn kernel booted`. The word is what the kernel measured, not a promise about quality. `rng_get_bytes` must refuse output while `unseeded`. The line format is the contract between W03 (prints it) and tests/boot/random.sh (checks it). W03 owns the print; agreed with L16, W03 asked to confirm (their branch c279dbd3 still prints a different `rng:` line).

## What is NOT trustworthy under QEMU
A QEMU guest is a test environment. Do not treat a `seeded` line from a QEMU run as evidence the entropy is good.
- **RDRAND/RDSEED**: whether they exist depends on the `-cpu` model. They are supplied by the emulator or host, not by a hardware source the guest can inspect. Their quality cannot be verified from inside the guest. run-qemu.sh uses `-cpu host` with KVM and `-cpu max` with TCG (read from the script). Whether the guest then sees RDRAND/RDSEED is not yet measured: not run.
- **TSC jitter**: the guest TSC is virtualized. Under KVM it follows the host TSC with scheduling noise. Under TCG it is derived from emulated time and can be far more regular. Jitter may be low or predictable, and is not a measure of physical noise.
- **Reproducibility**: record/replay or `-icount` make execution deterministic, so entropy from timing would repeat.
- **Bootloader bytes**: Limine-supplied data, if any, is only as good as the firmware and host behind it.
- **Snapshots and clones**: a VM restored from a snapshot restarts with the same pool state. Reseeding after restore is not implemented in this slice.
- **Only real hardware** can show that the sources behave as designed. No real-hardware run is planned: tests run in QEMU only (project rule).

## Measured by W01 earlier (their probe runs, not mine)
From `~/.cache/axiovarn/L16-W01/logs/serial-tcg.log` and `serial-kvm.log` (W01's entropy_hw stub on agent/L16-W01-t020, `ENTHW` lines, boot suite 7 of 7). These are W01's runs; I have not reproduced them.
- TCG, `-cpu qemu64`: CPUID shows no RDRAND or RDSEED. Only TSC jitter worked (mask 0x400), credit 0.
- KVM, `-cpu host`: RDRAND and RDSEED present and returned data (mask 0x300). TSC jitter failed its health test. The logs show `credit_bits=0 untrusted=1` for this stub, so they do not yet show a credited seed.
- Note: scripts/run-qemu.sh uses `-cpu max` under TCG, not `qemu64`. `max` may expose RDRAND, so my TCG result can differ from W01's. I will report what I measure.

## Policy (L16 decision, now implemented)
RDRAND/RDSEED are credited under a hypervisor, as with Linux's trust-CPU default. Measured results (see "Evidence so far"): KVM `-cpu host` is `seeded`, TCG `-cpu max` is `seeded` (it exposes RDRAND/RDSEED), and TCG `-cpu qemu64` is `unseeded` (the kernel prints `unseeded`, not `weak`; jitter is credited 0 under a hypervisor). `unseeded` under `qemu64` is expected and is not a failure. `tests/boot/random.sh` keys the expected state to the `sources=` mask the kernel prints, not to the accel: bit 8 or 9 set requires `seeded`, neither requires not seeded. Plainly:
- Under KVM the guest cannot verify the host CPU's RDRAND. `seeded` means "we chose to trust it", not "it was shown to be random".
- Under TCG, RDRAND/RDSEED emulation draws from the host, so `seeded` there means we trust the host's entropy. TCG jitter comes from the host clock through the emulator, is not independent entropy, and gets no credit.

## In-kernel check (W03)
Under `AX_BOOT_TEST` only, suite `random` (BEGIN, PASS/FAIL/SKIP `random.<case>`, END). Cases: seed line consistent with `rng_seed_state()`; if state 2, two 32-byte `rng_get_bytes` calls return 0, differ, and are not all zero; if state below 2, `rng_get_bytes` returns -1 and writes no bytes. Below state 2 the state-2 cases are SKIP, never PASS.
**This proves only that the call path works. It does not show that the output is random.** No statistical test is run. Status: written by W03 (random_selftest.c, 145f7a9c) and run in QEMU, see the evidence table.

## Flaky: TSC jitter under KVM (W01's runs, not mine)
In W01's 12 runs under KVM `-cpu host` (`~/.cache/axiovarn/L16-W01/logs/summary-kvm.txt`, each exit 33), the TSC jitter health test failed in 3 of them (3/12). The mask is `0x700` when jitter passes and `0x300` when it fails; the seed state is `seeded` either way, because RDSEED alone reaches 256 credited bits. So `sources=` under KVM is **not stable between boots**, and tests must not compare it to one fixed value. The judge keys on bits 8 and 9 only and accepts both. All of my KVM boots (UEFI and BIOS, above) happened to show 0x700; that is luck, not a guarantee.

Under TCG `-cpu qemu64`, W01's `summary-tcg.txt` shows the jitter test passing in 12 of 12 runs (mask 0x400, credit 0). That says nothing about quality: TCG jitter comes from a host clock. Seeding never depends on jitter. The in-kernel build I ran is W03 0e8edac6, after the fix that stopped it calling with STRICT.

## Two facts to keep straight
- **`-cpu max` under TCG exposes RDRAND and RDSEED** (measured: `sources=0x700`, `seeded`). scripts/run-qemu.sh uses `-cpu max` for TCG. Emulated RDRAND/RDSEED draw from the host, so `seeded` under TCG means we trust the host's entropy. Only `-cpu qemu64` (no RDRAND/RDSEED) gives a state below seeded.
- **The kernel prints no CPUID line.** The judge therefore cannot key to CPUID. It keys the expected state to the `sources=` mask the kernel prints: bit 8 or 9 set requires `seeded`, neither requires not seeded.

## The test
`tests/boot/random.sh` builds the boot-test ISO with `make test-iso` (-DAX_BOOT_TEST=1), boots it with scripts/run-qemu.sh (always `-display none`, isa-debug-exit), keeps the serial log under `~/.cache/axiovarn/L16-W05/`, and passes only if QEMU exits 33, the seed line is present once and well formed, and the log has no `AXV-TEST FAIL` or fault text. `--check LOG` judges an existing log without QEMU.
`tests/boot/random_judge_test.sh` tests that judge on made-up logs.

## Credit policy (W01, 2055d811; compile-time `AX_ENTHW_POLICY_DEFAULT` = TRUST_HV, STRICT is available)
- RDSEED: 8 bits per byte. This assumes the CPU, or under KVM the host CPU, delivers full entropy. We trust the hardware and the hypervisor completely and cannot verify either.
- RDRAND: 4 bits per byte, a deliberate haircut because it is DRBG output.
- TSC jitter: 1 bit per byte, and 0 under any hypervisor (the health test is crude).
- **Plainly: under KVM, `seeded` means "we trusted the host's RDSEED". Under TCG, RDRAND/RDSEED emulation draws from the host, so `seeded` there means "we trust the host's entropy". Neither is shown to be random from inside the guest.** TCG jitter is derived from a host clock and is not independent entropy.
- Not verified: bare metal. Everything here ran only in QEMU.

## Evidence so far
Final re-run on W03's final commits. Trial tree: a local scratch branch (never merged) = current main ee0bd7f5 + agent/L16-W02-T020 9e40c7c9 (not b2d30b6a), agent/L16-W01-t020 505048be, agent/L16-W03-t020 7f84d2d9 and its kmain hook agent/L16-W03-t020-kmain-hook abbfab4c, plus my test files from agent/L16-W05-t020. Built with `make defconfig && make test-iso`. Logs are kept locally under `~/.cache/axiovarn/L16-W05/final/` (not in the repo), sha256 in `LOGS.sha256` there. An earlier run on older commits is in `~/.cache/axiovarn/L16-W05/run` and `matrix`.

| Claim | Label | Result |
|---|---|---|
| Log judge accepts and rejects 20 made-up logs correctly | host-tested | tests/boot/random_judge_test.sh, 20 of 20 |
| UEFI, KVM, default `-cpu host` | run in QEMU with a log | Re-run on the final commits (`final/random-serial-*.log`): same results as before. exit 33. `random: seed_state=seeded sources=0x700`. Suite random: pass=4 fail=0 skip=1 (the refusal case is SKIP because the state is seeded). Suite boot 7 of 7. `run/random-serial-kvm.log` |
| UEFI, TCG, default `-cpu max` | run in QEMU with a log | exit 33. **`-cpu max` does expose RDRAND/RDSEED**, so the state is `seeded sources=0x700`, not weak. Suite random pass=4 fail=0 skip=1. `run/random-serial-tcg.log` |
| UEFI, TCG, `-cpu qemu64` (passed as `-- -cpu qemu64`) | run in QEMU with a log | exit 33. `seed_state=unseeded sources=0x400`: only jitter worked, credited 0. Suite random pass=3 fail=0 skip=3 (the three seeded-path cases are SKIP, the refusal cases PASS: `rng_get_bytes` fails and writes nothing). `run/random-serial-tcg-qemu64.log` |
| BIOS (SeaBIOS) KVM and TCG | run in QEMU with a log, judged from the log only | Booted with tests/boot/matrix.sh (`-cpu host` / `-cpu max`), which has no isa-debug-exit, so no exit 33 is claimed. Final re-run: BIOS KVM printed `seeded sources=0x300` (jitter failed, see Flaky) and BIOS TCG `seeded sources=0x700`; suite random pass=4 fail=0 skip=1 in both. `final/matrix/BIOS-*-1.log`. The earlier run on older commits showed 0x700 in both. matrix.sh itself reports FAIL on its own Limine-firmware-line check, which is unrelated to this test |
| Independent re-run by L16-W15 (their run, not mine) | run in QEMU with a log, by someone else | Same seed lines: UEFI tcg `-cpu max` seeded 0x700, tcg:qemu64 unseeded 0x400, kvm `-cpu host` seeded 0x700, each exit 33. matrix.sh BIOS and UEFI, KVM and TCG: seeded 0x700, banner before the seed line, suite random pass=4 fail=0 skip=1. Seed lines compared, logs not diffed byte for byte. W15's tree: main 3020094e + W02 9e40c7c9, W01 2055d811, W03 335ff9e8, W04 7772d0b3, W05 e93d0647 + W03's kmain hook. Logs: `~/.cache/axiovarn/L16-W15/run2/` |
| Output is random | **not claimed** | Not tested. The in-kernel suite only exercises the call path |
| Bare metal | **not run** | |

Note: W01's earlier probe said TCG `qemu64` stays "weak". The real kernel reports `unseeded` there, because jitter is credited 0 under a hypervisor. `unseeded` and `weak` are both "not seeded"; the judge accepts either.

## Not in this slice
`getrandom` syscall and `/dev/urandom` (need T008 syscall table and T009 VFS).
