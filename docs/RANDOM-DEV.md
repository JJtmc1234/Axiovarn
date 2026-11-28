<!-- SPDX-License-Identifier: MIT -->
# /dev/random and /dev/urandom: design note for L07's devfs (T020)

Author: L16-W07. Sections 3 and 4 are open to review by L16-W08 (see "Authorship" at the end).
Status: DESIGN ONLY. No code is written and nothing here has been run. Every statement about existing behaviour was read from `kernel/include/ax/random.h`, `kernel/core/random.c` and `docs/RANDOM.md` on main at 1bfad249. Host-tested and QEMU evidence for the generator itself is in `docs/RANDOM.md`; this note adds none.

## 1. Scope, and what is decided vs open

Scope: the two character devices `/dev/random` and `/dev/urandom` that L07's devfs exposes on top of the T020 generator. Out of scope: the generator, the `getrandom` syscall (L05, already built on `ax_rng_getrandom`), `/dev/hwrng`, per-process or per-namespace pools.

Not present on main when this was written: any devfs code, any character device ops table, any uid/capability check for kernel code, any waitqueue. Where the design needs them it says so and lists the need in section 5. This note does not invent their shape.

**Decided (this note proposes it as the design; L16 and L07 can still object):**
- D1. One pool. `/dev/random` and `/dev/urandom` are two names for the same generator, exactly like the `AX_RNG_RANDOM` flag, which is accepted and ignored.
- D2. Neither device ever returns output that the generator would refuse. Reads are built on `ax_rng_getrandom`, and no device read ever passes `AX_RNG_INSECURE`.
- D3. A device write absorbs bytes into the pool and credits nothing unless the writer is privileged (section 3).
- D4. Of the Linux ioctls, only `RNDGETENTCNT` is in the first cut (read only). `RNDADDTOENTCNT` and `RNDZAPENTCNT` are deferred, with reasons (section 4).
- D6. (Was O6; L16 decision.) The device layer hashes each written chunk with the exported `rng_blake2s` outside the lock and passes only the 32-byte digest to `rng_add_entropy` with credit 0. Reason: `RNG_LOCK` may run with interrupts off, and this keeps that critical section to about one compression instead of five. The measured lock hold time is not known; no measurement exists yet.
- D5. Both devices are plain nodes in devfs with ordinary modes; there is no side channel. Seed state is observable through `/dev/random`/ioctl and the boot line, and later through a status file (section 6).

**Open (not decided here; each needs an owner answer):**
- O1. Blocking: what `/dev/random` and `/dev/urandom` do while unseeded once a waitqueue exists (section 2.3).
- O2. What "privileged" means for credited writes and the ioctls, since no credential model exists yet (3.3).
- O3. Whether to export a debit-on-read entropy estimate at all (4.1).
- O4. Whether devfs permits `O_NONBLOCK` per open file description and `poll` readiness for these nodes (2.4).
- O5. Whether early userspace needs a way to learn that seeding is stuck (e.g. TCG `-cpu qemu64`) beyond `EAGAIN` (2.5).

## 2. Read semantics

### 2.1 What exists
`ax_rng_getrandom(buf, n, flags)` (random.h, random.c):
- `n > 256` or NULL `buf` with `n > 0` returns `-AX_EINVAL`; `n == 0` returns 0.
- State seeded (2): fills the buffer, returns `n`.
- Unseeded or weak (0, 1) with `AX_RNG_INSECURE`: returns `n` bytes that are explicitly not cryptographically secure.
- Unseeded or weak without `AX_RNG_INSECURE`: returns `-AX_EAGAIN` whether or not `AX_RNG_NONBLOCK` is set, because blocking is not implemented (`TODO(blocking getrandom)` in random.c; no waitqueue).
- The pool seeds at 256 credited bits. Credit is capped at 8 bits per byte and is the caller's claim, never verified.
- Concurrency: the core has no lock of its own. Callers use `RNG_LOCK`/`RNG_UNLOCK`. The device layer must therefore call only the `ax_rng_*`/`rng_*` entry points and must not hold the lock across a copy to user space.

**Binding rule (L16):** when L07's devfs lands, device `read` must follow what `ax_rng_getrandom` does: same return values, same errors, same refusal to emit insecure bytes. If `ax_rng_getrandom` changes (for example when blocking is implemented), the device follows it; the device layer must not carry its own seed-state logic.

### 2.2 Chunking
`ax_rng_getrandom` takes at most 256 bytes. A `read(2)` of any size is served by a loop of at most 256-byte calls into a kernel bounce buffer, each followed by a copy-out, with the bounce buffer wiped after the last chunk. No lock is held across a user copy. A fault on the user buffer after partial output returns the bytes already copied (short read), or `-AX_EFAULT` if none. A signal pending between chunks returns the short count, or `-AX_EINTR` if none (needs only the existing pending-signal check, not a waitqueue). Large reads give up the CPU between chunks so a huge read cannot hold a CPU (scheduler hook; see section 5, N4).

### 2.3 Seeded and unseeded behaviour (the part that is open)
Linux (since 5.18) makes `/dev/random` and `/dev/urandom` behave identically: both block until seeded once, then never block. Axiovarn's philosophy ("no artificially restricted..." and "ordinary computing never depends on AI/anything flaky") argues for the same simple rule, and for never returning predictable bytes silently. Proposal:

| State | `/dev/urandom` read | `/dev/random` read |
|---|---|---|
| seeded (2) | returns bytes, never blocks | same |
| not seeded (0, 1), blocking open | **intended: sleep until seeded** (O1) | same |
| not seeded, `O_NONBLOCK` | `-AX_EAGAIN` | same |

Decided: no device ever returns insecure bytes (D2). Decided: after seeding, neither device ever blocks again; the generator has no "entropy exhausted" state because `get_bytes_seeded` is a CSPRNG with fast key erasure and `rng.credited` is never decremented by reads.

Open (O1): the sleep. There is no waitqueue and no interruptible wait on main. Until one exists the only implementable behaviour is the same as `ax_rng_getrandom` today: return `-AX_EAGAIN` for blocking and non-blocking opens alike. That is a deviation from the table and is the interim behaviour. It means early boot programs that read `/dev/urandom` before seeding get `EAGAIN`, not a hang and not weak bytes. Two consequences to state plainly: (a) under TCG `-cpu qemu64` the state stays unseeded (docs/RANDOM.md), so such reads fail forever there; this is intended and testable; (b) a program that retries in a tight loop will spin, so the eventual sleep must be built (N3) rather than leaving `EAGAIN` as the long-term answer.

Alternative the devfs owner may prefer for `/dev/urandom` only: return insecure bytes via `AX_RNG_INSECURE` like some older systems. **Recommended against.** It converts an availability problem into silent weak keys, and D2 exists to prevent that. Raising this alternative is not decided against by L16; it needs an explicit decision recorded in docs/DECISIONS.md.

### 2.4 Flags, poll, size
- `O_NONBLOCK` is honoured per open file description once devfs has one (O4). Until then every read behaves as the `-AX_EAGAIN` row.
- `poll`/`select`: readable when state is seeded, never writable-blocked (writes never block). Needs a waitqueue to wake pollers when seeding completes (N3).
- `read` with a zero length returns 0 without touching the generator. `lseek` on either node is a no-op that returns 0 (Linux behaviour), position is not meaningful.
- `mmap` of either node is `-AX_ENODEV`.

### 2.5 Reporting stuck seeding
`EAGAIN` alone cannot tell a program "never going to seed" from "not yet". Proposed: the boot line `random: seed_state=... sources=...` stays the console contract, and section 6 adds a read-only status file so userspace can look without reading random bytes. Whether that suffices is O5.

## 3. Writing entropy

### 3.1 What exists
`rng_add_entropy(p, n, bits_credited)`: absorbs `n` bytes into the pool; credit is clamped to `8*n`; a first crossing of 256 credited bits derives the key. Output calls reseed when `pending >= RNG_RESEED_BITS` (256 fresh credited bits, checked inside `get_bytes_seeded` before generating). Credited bits are only ever added. Uncredited input is absorbed into the pool but changes the output key only when a later reseed runs.

### 3.2 Rules
- Write to either device calls `rng_add_entropy(buf_chunk, len, bits)` where the bits are chosen by this rule: **bits = 0 for any writer that is not privileged; bits = 0 for privileged writers too, unless they use the credited path in 3.4.** Plain `write(2)` therefore never credits. This matches Linux, where `write` to `/dev/random` mixes but does not credit, and crediting needs `RNDADDENTROPY`.
- Writes always succeed in full, never block, and are chunked at the same size as reads (256 bytes) with no lock across a user copy.
- Why unprivileged writes are accepted at all: mixing is harmless. The pool is a hash chain, so any attacker-chosen input cannot reduce its entropy below what the honest inputs gave it; it can only fail to add any. A boot script may write a saved seed file with plain `cat seed > /dev/urandom`; it is mixed into the pool and is harmless. It shapes the first key only if it arrives before first seed. After seeding it reaches the output key only at the next reseed, which needs 256 fresh credited bits, and on main nothing credits after boot (the only non-test callers of `rng_add_entropy` are in `random_boot.c`, run once at boot). So a post-seed write has no effect on output until a credited source or a privileged credited write exists. Why they are not credited: credit is unverified by design (random.h), so crediting would let any local process mark the pool as seeded with 32 known bytes. This is the rule JJ's task statement asked for and the primary threat in this note.
- A saved-seed file written by `cat` is therefore **not credited** and is not "restored into the output"; the system still has to seed from hardware. A privileged boot service that trusts the stored seed may credit through 3.4.

### 3.3 Privilege (open, O2)
"Privileged" needs a check the kernel does not have on main (no credential or capability code exists in `kernel/include`; only uid fields in the ABI structs). The design therefore names the check, not the mechanism: a single predicate `ax_cred_may_credit_entropy(task)` (N5). Until it exists the safe default is that it returns false for everyone, so no write is ever credited. That default needs no new code beyond the constant. The administrator-control philosophy ("no artificially restricted administrative access") means the predicate must be satisfiable by root and by an explicit grant, not by a hard-coded uid.

### 3.4 Credited writes
Only through the ioctl `RNDADDENTROPY` equivalent, which this note does **not** include in the first cut (section 4). Without it no userspace can credit, and the only credited sources are boot-time hardware sources (RDSEED etc., W01/W03). That is acceptable for the first cut and is the most conservative choice.

### 3.5 What is not decided
- Whether mixing must be rate limited so a flood of writes cannot make `RNG_LOCK` hold times unbounded. Each chunk is bounded at 256 bytes, but `rng_add_entropy` hashes 8 + 32 + 256 bytes under `RNG_LOCK`, about five BLAKE2s compressions. W08 suggests (RANDOM-RESEED.md section 7) that the device layer hash each chunk with the exported `rng_blake2s` outside the lock and pass the 32-byte digest with credit 0, so only one compression runs under the lock. L16 adopted this: decision D6. No rate limit is proposed; revisit if profiling shows interrupt latency impact.
- Whether writes should be refused when the opener is not allowed to open the node at all; that is devfs mode bits, not this note.

## 4. ioctl subset

Only operations justified by a named user and a safe permission are proposed. All use the existing generator state read-only unless stated.

### 4.1 RNDGETENTCNT (decided: include, read only)
Returns an `int` entropy count. **What it returns is the one fact that must be stated carefully.** The generator keeps `rng.credited`, a cumulative saturating counter of bits ever credited, and `rng.pending`, credited since the last reseed. Reads do not debit either. Linux returns a debiting estimate (the old model); Axiovarn has none, so the honest value is `min(credited, 256)` as "the pool is seeded to at least this many bits", i.e. 0 to 256. That is not an estimate of unpredictability beyond the seed threshold. The user is a diagnostic tool, a seed-state check in early init, and tests. Permission: any opener (it reveals only a number the boot line already prints).
Needs new API (N1): `unsigned rng_credited_bits(void)` returning the saturated count, read under `RNG_LOCK`. The seed state alone (`rng_seed_state()`, existing) is enough for a boolean, so N1 is only needed to match the Linux return value.

### 4.2 RNDADDTOENTCNT (decided: not in the first cut)
Adds credit without adding data. This can only increase the claimed credit, which is unverified by design, so it is the most dangerous operation here and has no user today: a privileged seeding service can use a credited write instead. If added later it needs the privilege predicate (N5), must credit nothing beyond data that was actually written through the same descriptor, and has no API on main (`rng_add_entropy` always pairs data with credit). Not proposed.

### 4.3 RNDZAPENTCNT (decided: not in the first cut)
Zeroes the entropy count. On Linux this was a legacy admin tool. On Axiovarn it has no honest meaning: `rng.credited` is never decremented and the key already derived stays in use, so zeroing the count would make the state lie ("unseeded" while output continues from a seeded key). A real "re-seed from scratch" would also need to rekey and re-gate output, which is a new generator operation and a security decision (N2, open). Not proposed. Mapping the number to the Linux constant is not promised either.

### 4.4 RNDADDENTROPY (open, O2)
The Linux call that mixes bytes and credits in one step. This is the only sane way for userspace to credit (3.4). It is not included because of the missing privilege predicate (N5); it is the first addition recommended once N5 exists. Needs no new generator API: it is `rng_add_entropy(p, n, bits)` as is.

### 4.5 Permissions summary
| Request | Who | Notes |
|---|---|---|
| `RNDGETENTCNT` | any opener | read only |
| `RNDADDENTROPY` | `ax_cred_may_credit_entropy` (N5) | deferred |
| `RNDADDTOENTCNT` | not proposed | |
| `RNDZAPENTCNT` | not proposed | |
Unknown ioctl: `-AX_ENOTTY`. Request numbers use Linux's encodings only if L05's ioctl table adopts them; this note does not allocate numbers.

## 5. New API this design needs (listed, not implemented)
| ID | Item | Why | Owner (suggested) |
|---|---|---|---|
| N1 | `unsigned rng_credited_bits(void)` (saturating, under `RNG_LOCK`) | `RNDGETENTCNT` value | L16 |
| N2 | A rekey-and-regate operation (what a real "zap" would be). Same operation as W08's `rng_note_discontinuity`: one name, owned in RANDOM-RESEED.md | only if `RNDZAPENTCNT` is ever wanted | L16 / W08, security review first |
| N3 | A waitqueue woken when the state first reaches seeded. A credited device write can cross 256 bits too, so W08's `rng_take_seeded_event` (test-and-clear after `RNG_UNLOCK`) covers it, not only `rng_tick`, and an interruptible wait in the read path; also fixes the `TODO(blocking getrandom)` | blocking read, `poll`, O1 | L16 with L05 (block_intr) |
| N4 | A yield hook between chunks of a large read | CPU hogging by huge reads | L05 |
| N5 | `ax_cred_may_credit_entropy(task)` privilege predicate | credited writes, ioctls | L07 and L05 (credentials) |
| N6 | devfs: char device registration with read, write, ioctl, poll and per-open `O_NONBLOCK` | everything above | L07 |
| N7 | A read-only status node (section 6) | seed state for userspace | L07 |
No generator interface is changed by this note. N1 is additive.

## 6. File semantics ("everything is a file where practical")
- `/dev/urandom` and `/dev/random`: character devices, mode 0666 (readable and writable by all). Writes are safe for everyone because they cannot credit (D3). The mode is a default, not a restriction: an administrator may change it, and nothing in the kernel hard-codes a refusal (philosophy: no artificially restricted administrative access).
- Everything one would want to know about the generator is readable as a file. Proposed: a read-only text file `/dev/random-status` (or the devfs's introspection area, L07's choice), world readable, one line in the format the boot line already uses: `seed_state=<unseeded|weak|seeded> sources=0x<hex>`; it is `rng_seed_state()` and `rng_hw_source_mask()` formatted, both existing calls. It never contains secret state: no pool, key, counter or credit total beyond the 0 to 256 cap in 4.1.
- No file exposes `/dev/random`'s bytes except reading it, and no file exposes the pool, the key or `rng.calls`.
- Ordinary file operations behave as in 2.4: `read` returns random bytes, `write` mixes, `lseek` is a no-op, `mmap` is unsupported, `stat` reports a character device.
- No kernel feature other than reading these nodes and `getrandom` consumes random bytes through a different path; there is no hidden interface that bypasses D2.
- Seed state is also visible in the boot log line, which stays the test contract (tests/boot/random.sh).

## 7. Interaction with the existing tests
This note changes no test. When the devices exist, the host and boot tests that should follow are: a read before seeding returns `-AX_EAGAIN` and no bytes (QEMU `-cpu qemu64`); two seeded reads differ and are not all zero; an unprivileged write does not change `rng_seed_state()`; a short buffer fault returns a short read. Each must be run before it is claimed; none has been run for this note.

## Authorship
Sections 3 and 4 were drafted by L16-W07 and reviewed by L16-W08 (reviewed text 8ccb108e), who checked the facts against random.c and asked for three wording fixes, applied here. `rng_credited_bits` (N1, cumulative) is separate from W08's `rng_pending_bits`. Reseed behaviour is owned by docs/RANDOM-RESEED.md (branch agent/L16-W08-reseed, 34d59c75).
