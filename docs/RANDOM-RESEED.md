<!-- SPDX-License-Identifier: MIT -->
# RNG reseed policy once there are timers and interrupts (T020 / T006)

Owner: L16-W08, with L16-W07 (RANDOM-DEV.md). Companion to docs/RANDOM.md.
Status: DESIGN ONLY. No kernel code is written or changed by this document. Nothing here has been run.

Read for this document: kernel/include/ax/random.h, kernel/core/random.c, kernel/core/random_boot.c,
kernel/include/ax/entropy_hw.h, kernel/include/ax/irq.h, kernel/include/ax/lapic_timer.h, docs/RANDOM.md
(main at 1bfad249).

## Labels used below
- **DECIDED**: already in the code or in a recorded L16 policy. Cited with its source.
- **PROPOSED**: this document's recommendation. Needs L16 sign-off before anyone implements it.
- **OPEN**: a question this document cannot settle. Listed again in the last section.
- **Not measured**: no number exists. None is invented here.

## 1. What exists today (facts from the code)
- DECIDED. Seed at 256 credited bits (`RNG_SEED_BITS`). Reseed when 256 fresh credited bits have accumulated
  (`RNG_RESEED_BITS`). Credit is capped at 8 bits per input byte and is the caller's claim, never verified.
- The reseed is **lazy**. `rng_add_entropy` only reseeds at the first seed. Afterwards it absorbs the input into the
  pool and counts `pending`. The key changes in `get_bytes_seeded` (and so in `rng_get_bytes` and `ax_rng_getrandom`)
  when `pending >= RNG_RESEED_BITS` at the start of an output request. With no output request there is no reseed.
- Every request ends with fast key erasure, so a later state compromise does not reveal earlier output. Only a reseed
  *recovers* from a compromise (new entropy the attacker did not see).
- **Finding: after boot nothing ever reseeds.** The only callers of `rng_add_entropy` outside the tests are in
  random_boot.c, and they run once. No later source exists, so `pending` stays 0 forever. The reseed rule is
  implemented and idle. The first job of this policy is to say what feeds it.
- The core has no clock, no lock, no logging. `RNG_LOCK` is a no-op unless defined before random.h is included.
- Interrupts: LAPIC, IOAPIC and the 100 Hz LAPIC timer exist but sit behind `AX_ARCH_ENABLE_INTERRUPTS=1`
  (default 0, TODO.md T006). There is no SMP yet. Handlers run with interrupts off (irq.h, ISA API comment).
  The timer tick is a frame-returning handler: EOI is sent before it runs and the scheduler may switch threads.

## 2. Entropy sources that become available

### 2.1 Credit rule (PROPOSED, one rule for every new source)
**Mix always, credit rarely.** Every timing sample goes into the pool with credit 0. A source earns credit only
through a written, measured justification recorded in docs/RANDOM.md. Mixing with 0 credit is free of risk: it cannot
make the state look better than it is, and the next reseed absorbs it.

### 2.2 Timer and IRQ jitter
What it is: the low bits of the TSC at interrupt entry, the interrupt vector, and a per-CPU event counter. The signal
is the unpredictable part of the delay between an external event and the CPU noticing it.

| Environment | Credit | Why |
|---|---|---|
| Under any hypervisor (CPUID.1:ECX[31]) | **0** | Delivery is virtual. Under TCG it derives from a host clock, and under record/replay or `-icount` it is deterministic. Same stance as TSC jitter in entropy_hw.h (credit 0 under a hypervisor). |
| Bare metal | **0 until measured** | No bare-metal run is planned (project rule: tests in QEMU only), so no min-entropy figure can exist. |

- DECIDED by analogy (entropy_hw.h): TSC jitter is credited 0 under a hypervisor.
- PROPOSED: the IRQ/timer source is credited 0 everywhere until someone supplies a measurement. "Justified" would
  mean: a recorded bare-metal capture, a stated min-entropy estimate for the delta distribution, and a haircut of at
  least 2x below that estimate. A periodic timer driven by the same crystal as the TSC adds little independent
  entropy, because both come from one oscillator. That argues for crediting device interrupts (disk, NIC, keyboard)
  before the local timer, if anything is ever credited.
- Consequence, stated plainly: with credit 0 the 256-bit reseed rule is **never triggered by IRQ jitter**. IRQ jitter
  still matters, because it is mixed into the pool and makes the pool at each reseed depend on timing an attacker did
  not observe. But it cannot be counted as the thing that "recovers" the generator.

### 2.3 Hardware sources re-collected after boot
- DECIDED (policy, entropy_hw.h): RDSEED 8 bits per byte, RDRAND 4 bits per byte, trusted under KVM (TRUST_HV).
- PROPOSED: since IRQ jitter earns nothing, the thing that actually satisfies `RNG_RESEED_BITS` is a periodic
  `entropy_hw_collect` call from a non-interrupt context (see `rng_tick` below). 32 RDSEED bytes = 256 bits. With RDRAND
  only, 64 bytes = 256 bits. This makes reseeds real, but only where RDRAND or RDSEED exists.
- Where neither exists (TCG `-cpu qemu64`, `-cpu max` is not that case): no credited source, the state stays
  `unseeded`, and no reseed ever happens. That is intended and must stay visible, not papered over.
- Honest limit: a reseed from RDSEED under KVM is only as good as the host CPU. It recovers from a *guest-state*
  compromise. It does not help against an attacker who controls the host or the instruction.

**What periodic RDSEED/RDRAND re-collection buys, so you can judge whether it is worth the API (PROPOSED feature).**
Two different properties are easy to mix up:
- *Forward secrecy* (past output stays safe after the state leaks) is **already provided** by fast key erasure: every
  request replaces the key with keystream that is never output. Re-collection adds nothing here.
- *Recovery from a compromise* (future output becomes unpredictable again; also called backward secrecy or
  post-compromise security) is what re-collection buys. Without it, an attacker who once reads the key and pool (a
  kernel memory disclosure, a snapshot, a VM clone, a core file) can compute **all future output forever**, because
  the key evolves deterministically and no new input ever arrives. With a reseed of 256 fresh credited bits, the
  attacker must guess those bits to keep tracking the generator.
Cost: one RDSEED call of 32 bytes plus one pool absorb and one reseed (about 5 BLAKE2s/ChaCha20 block operations, not
measured), once per interval (3.2 proposes 60 s). Limits: it only works if the hardware source is trusted (TRUST_HV),
it is nothing against an attacker who also controls the host or RDSEED, and it does nothing where no hardware source
exists. Whether a kernel-memory-disclosure threat is in scope for this milestone is a question for L16; if it is not,
the feature can wait and nothing else in this document depends on it.

### 2.4 Other sources (listed, not decided)
Device interrupt timing, virtio-rng, a seed passed from the previous boot, the hypervisor's VM generation id. Each
would go through 2.1: mixed always, credited only with a recorded justification. All OPEN.

## 3. When to reseed

### 3.1 Rules
1. **First seed** (DECIDED, random.c): at 256 credited bits, immediately, inside `rng_add_entropy`.
2. **Threshold reseed** (DECIDED, random.c): 256 fresh credited bits, applied lazily at the next output request.
   Keep it. 256 bits means an attacker who knows the old state cannot brute force the new key by guessing the added
   input. Do not lower `RNG_RESEED_BITS` to "reseed more often", because that weakens exactly this property.
3. **Periodic credited collection** (PROPOSED): `rng_tick(now)` asks for hardware entropy at a fixed interval so that
   rule 2 can fire at all after boot (see 2.3).
4. **Sampled IRQ data** (PROPOSED): drained into the pool by `rng_tick`, credit 0 (see 2.2 and 5.2).
5. **No reseed** because a thread called `getrandom`: output never resets or forces a reseed, which would let a
   caller drain credit or force cost.
6. **Discontinuities** (OPEN): snapshot restore, VM clone, resume from suspend, or a changed VM generation id mean the
   pool state may be duplicated elsewhere. docs/RANDOM.md already says "reseeding after restore is not implemented".
   A `rng_note_discontinuity` call (below) would force a reseed at the next opportunity. Whether output is also
   re-gated until fresh credited bits arrive is OPEN, and is the same question as RANDOM-DEV.md N2 (a "rekey and
   re-gate" operation): they must become one API, not two. What triggers it needs a platform source that does not
   exist yet.

### 3.2 Rate limits (PROPOSED, all numbers are starting points, **not measured**)
Rate limits protect CPU time and keep reseeds batched. They are not the security margin; the 256-bit threshold is.
- **Handler side:** at most one lock-free sample per event, no hashing in the handler (5.2). Cost is a few loads and
  xors. No BLAKE2s in interrupt context.
- **Drain side:** `rng_tick` drains at most once per 1 s of supplied time, or when 64 samples are queued, whichever
  is later than 100 ms since the last drain. Value open.
- **Reseed side:** after the first seed, a reseed applies at most once per `RNG_RESEED_MIN_INTERVAL_MS` (proposal:
  1000). `pending` keeps accumulating while waiting, so no credit is lost. The first seed ignores the limit. A
  request that arrives while a reseed is rate-limited just uses the current key.
- **Credit per source per interval:** cap what one source can credit per drain (proposal: no source may supply
  more than `RNG_RESEED_BITS` per interval). A buggy or overcredited source then cannot trigger back-to-back reseeds.
- **Collection side:** hardware re-collect no more than once per 60 s (proposal). RDSEED can fail or be slow, so
  `entropy_hw_collect` already has bounded retries; a failure is simply "no credit this round".
- Not measured: cost of one `rng_add_entropy`. By reading the code it is one BLAKE2s compression when the input is
  24 bytes or less (hash input is 32 pool + 8 length + n), two for up to 88, plus 3 more if it triggers the first seed.
  An output request is up to 5 ChaCha20 blocks for 256 bytes, plus 2 BLAKE2s compressions on a reseed. Cycle counts
  have never been taken. Do not quote a latency until someone measures it.

## 4. IRQ and SMP safety

### 4.1 The hook today, and W02's header
`RNG_LOCK(flags)` / `RNG_UNLOCK(flags)` is a macro pair used only by random.c. On main the default is a no-op, valid
only for single-threaded early boot.

L16-W02 is adding the kernel-build default in `kernel/include/ax/random_lock.h` (branch `agent/L16-W02-rnglock`,
b987a48f, read by me, not merged and not run by me). Per its comments: `random.h` includes it only for freestanding
builds without `AX_HOST_TEST` when the includer has not defined `RNG_LOCK`; it is
`RNG_LOCK(flags) = ax_sched_irq_save()` and `RNG_UNLOCK(flags) = ax_sched_irq_restore(flags)`. It **disables interrupts on
this CPU only and does not exclude other CPUs**; an SMP spinlock is explicitly still needed. W02 also notes the
syscall path runs with IF=0 today. **This document does not propose a second header.** It relies on W02's.

### 4.2 What must change before interrupts or SMP feed the RNG (PROPOSED)
1. **Define the hook for random.c.** Until W02's `random_lock.h` is merged, nothing does, so enabling
   `AX_ARCH_ENABLE_INTERRUPTS` with any IRQ-side caller is unsafe. Once merged, the single-CPU case is covered. What
   remains for this policy: (a) add a spinlock inside that header's macros before more than one CPU runs kernel code
   (OPEN: owner and timing, tied to SMP bring-up); (b) the core then depends on `ax/sched.h` through that header in
   kernel builds only, while host builds stay no-op, which W02's include rule already keeps.
2. **Interrupts off on the holder.** The lock must be irqsave. If a handler on the same CPU can call `rng_*` and the
   holder had interrupts enabled, that CPU deadlocks on itself.
3. **Never from NMI or machine-check.** An NMI can arrive inside an irqsave critical section, so no `rng_*` call is
   allowed there. State this in random.h when it is implemented.
4. **No calls out of the lock.** Nothing inside `RNG_LOCK` may call printk, the allocator, or wake a thread. The
   blocking-`getrandom` TODO (random.c) needs a wake when the state becomes seeded: record "became seeded" under the
   lock, and wake **after** `RNG_UNLOCK`, otherwise scheduler locks nest inside the RNG lock.
5. **`rng_init` after SMP** is already documented as the caller's job to serialize. Keep it boot-only.
6. **Document the hold time.** Longest critical section today: `ax_rng_getrandom` of 256 bytes (5 ChaCha20 blocks and
   optionally a reseed), all under the lock. Likely microseconds, not measured. With irqsave that is interrupt
   latency on that CPU, and on SMP a spin time for the others. A cheap improvement exists: produce the keystream
   from a copy of the key outside the lock (take the lock only to copy the key and erase it). That is a core change
   and is OPEN.

### 4.3 How not to call `rng_add_entropy` from a handler
`rng_add_entropy` does a BLAKE2s absorb under the lock. A handler must not call it directly:
- on SMP it can spin behind a long `getrandom` on another CPU, inside an interrupt;
- the timer tick sits on the scheduler path (EOI first, then the handler, possibly a context switch);
- there is no bound on how often a device interrupt fires.

PROPOSED pattern, which is the same shape other kernels use (a per-CPU fast pool):
1. The handler (or the common dispatch point, `ax_irq_dispatch`) calls **`rng_note_irq(vector, tsc)`**. It mixes
   those words and a counter into a small per-CPU state with a few xors and rotates. No lock, no BLAKE2s, no loop.
   Concurrent access is safe because only the owning CPU touches its state, with interrupts off.
2. A non-interrupt context calls **`rng_tick(now_ms)`**, from the timer bottom half, a kernel thread or the idle
   path, never from the handler itself. It takes the per-CPU state, calls `rng_add_entropy(..., credit 0)`, and applies
   the rate limits of 3.2.
3. Optional **`rng_try_add_entropy`**: same as `rng_add_entropy` but uses a trylock and returns -1 when the lock is
   busy. Dropping an entropy sample is harmless, so a handler that wants to feed something immediately may use this.
   It must still not be used for credited data it cannot afford to lose.
4. Single CPU, no SMP: one static instance of the per-CPU state is correct, because handlers run with interrupts off.
   Per-CPU storage is needed before SMP. Not located in the tree yet (only `ax_usermode_percpu`, usermode.h).

## 5. New API (PROPOSED, **not implemented**)
All additive. No frozen call changes. Names are proposals for L16 to rename.

| Call | Context | Purpose |
|---|---|---|
| `void rng_note_irq(unsigned vector, uint64_t tsc)` | handler, NMI not allowed | lock-free sample into the per-CPU fast pool, credit 0 (4.3) |
| `void rng_tick(uint64_t now_ms)` | thread or bottom half only | drain fast pools, request periodic hardware collection, apply 3.2 limits, report "became seeded" for the wake |
| `int rng_try_add_entropy(const void *p, size_t n, unsigned bits)` | any irq-off context | trylock variant, -1 if busy |
| `void rng_note_discontinuity(void)` | thread | snapshot, resume, clone: force a reseed and require fresh credit (3.1 rule 6) |
| `uint64_t rng_reseed_count(void)` | any | counter for tests and the boot log |
| `uint64_t rng_pending_bits(void)` | any | read `pending`, for tests. Separate from RANDOM-DEV.md N1 `rng_credited_bits()` (cumulative `credited`, used for RNDGETENTCNT); the two must not be conflated |
| `int rng_take_seeded_event(void)` | after `RNG_UNLOCK`, any | test-and-clear "state just became seeded", set inside `rng_add_entropy` whichever caller crossed 256. Lets RANDOM-DEV.md N3 wake sleepers outside the lock. `rng_tick` alone is not enough: a credited device write can cross the threshold too |
| `RNG_RESEED_MIN_INTERVAL_MS` | constant | rate limit (3.2) |

The core stays clockless: time arrives as an argument to `rng_tick`, so it remains host-testable.

## 6. What is decided and what is open

### Decided (already in code or recorded policy)
- Seed at 256 credited bits; reseed when 256 fresh credited bits accumulate; lazy reseed at output (random.c).
- Credit is capped at 8 bits per byte and never verified (random.c).
- RDSEED 8, RDRAND 4, trusted under KVM (TRUST_HV); TSC jitter 0 under a hypervisor (entropy_hw.h, L16).
- The core has no lock of its own, the hook is `RNG_LOCK`, and `rng_init` is early-boot only (random.h).
- Bootloader data and the early TSC are credited 0 (random_boot.c).

### Proposed here, awaiting L16
- Mix-always-credit-rarely as the rule for every new source (2.1).
- IRQ and timer jitter credited 0 everywhere until a recorded measurement says otherwise (2.2).
- Periodic hardware re-collection from `rng_tick` so reseeds happen at all (2.3, 3.1).
- The fast-pool pattern, and no hashing, no lock and no BLAKE2s in a handler (4.3).
- The rate limits and the API in sections 3.2 and 5, with their numbers.
- Use W02's `random_lock.h` (irqsave, one CPU) as the lock; add a spinlock on SMP; no `rng_*` call from NMI (4.2).

### Open
- Who supplies the clock for `rng_tick`, and where the bottom half runs, given the scheduler is not final.
- The actual rate-limit values, and the cost of the critical sections. **Not measured.**
- Whether to move keystream generation out of the lock (4.2.6).
- Per-CPU storage mechanism for SMP.
- What platform signal triggers `rng_note_discontinuity`.
- Whether any source beyond RDSEED and RDRAND ever earns credit, and under what recorded measurement.
- Whether a reseed should be allowed with no output request at all (eager reseed from `rng_tick`), instead of
  lazy. Lazy is simpler and costs nothing when nobody asks for randomness; eager shortens the exposure window after
  a compromise. Not decided.
- Blocking `getrandom` and its wake (needs the waitqueue noted in random.c).
- Nothing in this document is verified on bare metal. Everything runs in QEMU only.

## 7. Relationship to docs/RANDOM-DEV.md (agreed split with L16-W07)
- This file owns what happens inside the generator after entropy arrives: reseed trigger, `pending`, rekey, rate
  limits, lock and IRQ rules. RANDOM-DEV.md owns the devfs-facing rules and points here for reseed behaviour.
- **Effect of an uncredited write, precisely.** It is absorbed into the pool with `pending` unchanged. Before the
  first seed it does shape the first key (the pool is hashed into it). After the first seed it changes the output key
  only at the next reseed, and a reseed needs 256 *credited* bits. Since nothing credits after boot (section 1), a
  plain `cat seed > /dev/urandom` after seeding has **no effect on output until a credited source exists** (2.3) or a
  privileged credited write happens. "Harmless to mix" is true. "Restores the saved seed into output" is not.
- **Write cost.** A device write chunk of 256 bytes is hashed as 40+256 bytes, about 5 BLAKE2s compressions under
  `RNG_LOCK`, not one. On SMP an unprivileged flood of writes could hold the lock against `getrandom` and the IRQ
  drain. PROPOSED fix, no new core API: the device layer hashes each chunk with the existing exported
  `rng_blake2s` **outside** the lock and passes the 32-byte digest to `rng_add_entropy` with credit 0, which is one
  compression under the lock. Open for L16.
- Credited writes (a future `RNDADDENTROPY`) go straight to `rng_add_entropy`. Whether they are subject to the
  per-source credit cap in 3.2 is OPEN. Default proposal: yes, with the cap applied by the device layer.
- `RNDGETENTCNT` (`min(credited, 256)`) is consistent with the core: `credited` is cumulative and never debited.
