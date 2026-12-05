# ARM64 translation and native block caching

The ARM64 backend on Windows x64 uses interpretation as its baseline. ARM64-to-x64 native blocks and disk reuse can be enabled explicitly. These features are independent of the image ART Java JIT. Experimental caching defaults to off; component correctness and application performance require separate validation.

See the [translation architecture](../architecture/arm64-translation-design.md) for component contracts, ART AOT/JIT integration, and proposed extensions. Bounded in-process pretranslation is available as described below; the independent worker and persistent native OAT ownership extensions remain unimplemented.

## Configuration

### Optional Dynarmic computation backend

Configure with `cmake --preset x64 -DSTONE_TESTS=ON -DSTONE_DYNARMIC=ON` to build the
experimental Dynarmic adapter. This fetches the pinned source and dependencies
described in [Dynarmic provenance](../third-party/dynarmic.md). Set
`STONE_ARM64_DYNARMIC=1` for an application launch to select it. Requesting this
backend in a build without it fails explicitly. The build option and launch
selection both default to off; ART Java JIT/AOT remains independent.

The adapter admits hot straight-line integer computation from immutable
ELF code, with at least 12 instructions per runtime prefix to amortize state
transfer. Shorter prefixes retain the existing executor. Each entry validates the
current code range and source bytes. A
synthetic internal stop bounds execution to at most 31 instructions and is never
written to guest memory. Register and NZCV results return to the existing
interpreter, which retains SP validation, memory access, branches, imports,
signals, floating point, SIMD, exclusive accesses and mutable code. The native
block compiler can remain enabled. In that configuration Dynarmic only admits
prefixes starting with additional integer lowering (carry arithmetic,
extract and integer bit-reversal/count operations), leaving the existing native
compiler's supported loops in place. A bounded thread-local admission cache
rechecks owner, PC, bias and source bytes. Enabling this adapter
does not enable unchecked memory access or relax the signal polling budget.

Each participating thread has its own non-reentrant Dynarmic engine. At most
eight engines reserve 8 MiB of code space each; other threads retain the ordinary
executor. Engines clear translations when their ELF identity or load bias
changes, or when a previously recorded source prefix changes. They do not write
Dynarmic code to the native disk cache. Session completion reports actual
`[arm64-dynarmic]` execution counts. Those counts establish backend use, not an
application speedup.

With this build option enabled, `stone-core-arm64-dynarmic` checks integer
results, NZCV, unsupported boundaries, source replacement, polling limits and
thread isolation. The benchmark's `-Compare Dynarmic` mode keeps native blocks
enabled in both processes and requires actual Dynarmic execution when selected.
Its integer rotate-mixing loop checks repeated extract/multiply-add/XOR
operations against an independent unsigned C++ result, with a separate untimed
256-iteration warmup.
These timings exclude initial engine creation and do not establish APK startup
or page responsiveness. Application acceptance and controlled timings remain required
before changing defaults.

### Native block options

| Environment variable | Behavior and default |
| --- | --- |
| `STONE_ARM64_BLOCK_JIT=1` | Enable in-process native blocks; off by default |
| `STONE_ARM64_DISK_CACHE=1` | Allow persistent reuse of hot static ELF blocks; off by default, requires native blocks |
| `STONE_ARM64_PRETRANSLATE=1` | Prepare static ELF function-entry blocks during loading; off by default, requires native blocks and disk cache |
| `STONE_ARM64_LOCAL_DIRECT=1` | Use a single-slot local index for comparison; the default is a four-way short-tag index |
| `STONE_ARM64_LOCAL_CACHE_GROW=0` | Retain the 256-slot local cache for comparison; conflicting long-lived executors grow by default |
| `STONE_ARM64_LOCAL_CACHE_LARGE=1` | Use 4096 four-entry buckets after growth; off by default, which retains 512 buckets |
| `STONE_ARM64_HOTNESS_DIRECT=1` | Use direct-index hotness admission for comparison; the default retains four candidates per bucket |
| `STONE_ARM64_BLOCK_CHAIN=1` | Chain cache hits for static ELF blocks within the polling budget; off by default |
| `STONE_ARM64_SCALAR_TRANSFERS=1` | Prepare 32-bit/64-bit unsigned-offset and register-offset scalar transfers in native code; checked copying remains in the interpreter callback; off by default |
| `STONE_ARM64_CRC32_CAPABILITY=1` | Advertise emulated CRC32 through ARM64 `AT_HWCAP` and Bionic IFUNC arguments; off by default |
| `STONE_ARM64_SHORT_VENEERS=1` | Admit hot three-instruction static ELF IP0/IP1 `ADRP; ADD; BR` veneers; off by default |
| `STONE_ARM64_SHORT_CALLS=1` | Admit hot two-instruction static ELF `LDR Xt, [Xn, #imm]; BLR Xt` calls with a 64-bit unsigned-offset load; off by default |
| `STONE_ARM64_STACK_STORE_TRACE=1` | Continue a dynamic-code block after stores only to checked guest stack memory; off by default |
| `STONE_ARM64_ELF_DATA_CACHE=1` | Cache data ownership for permanently published ELF images; off by default |
| `STONE_ARM64_COMPACT_PC=0` | Disable adjacent-PC address reuse for comparison; reuse is enabled by default |
| `STONE_ARM64_CACHE_EAGER=1` | Admit cached blocks early for comparison; the default uses the normal hotness threshold |
| `STONE_ARM64_CACHE_PRELOAD=1` | Read persistent artifacts during registration; the default loads lazily on actual block requests |
| `STONE_ARM64_CACHE_COMPRESSION=1` | Attempt payload compression before DPAPI protection; off by default |
| `STONE_ARM64_MAPPING_FIRST=0` | Query cached mapping hits after the current ELF/TLS for comparison; the default queries mappings first |
| `STONE_ARM64_PROFILE` | Sample interpreted and native block execution statistics; disable for performance baselines |
| `STONE_ARM64_CACHE_TIMING` | Time cache stages; disable for performance baselines |

These options affect the native execution backend, not ART Java AOT/JIT. See [diagnostics](../development/diagnostics.md) for diagnostic procedures.

The interpreter implements `CRC32B/H/W/X` and `CRC32CB/CH/CW/CX` for both IEEE
and Castagnoli polynomials, including register aliases, zero registers and
32-bit destination clearing. These instructions retain NZCV and do not access
guest memory. Native blocks stop before them and use interpreter fallback.
Capability advertisement is selected once per process; configure it before
loading native libraries. Both forms of Bionic IFUNC capability arguments agree
with translated `getauxval(AT_HWCAP)`. Other optional capability bits remain zero.
CRC instruction availability does not establish application performance gains.

## Pretranslation during loading

With native blocks, disk cache, and pretranslation enabled, the Android loader prepares up to 64 unique aligned `STT_FUNC` export entries per ordinary ARM64 library after relocation and protection, before its constructors run. The process allows 768 ordinary entry attempts and reserves another 256 for the image runtime's `libart.so` or `libartd.so`, which may prepare up to 256 entries. Dependencies cannot consume the ART reservation before ART loads. The combined process limit is 1024 attempts.

Data exports, untyped symbols, IFUNC resolvers, unaligned addresses, duplicate entries, and writable source pages are excluded. The loader does not scan every executable byte, follow a control-flow graph, or invoke guest code to discover entries. Libraries without usable function exports retain ordinary runtime discovery and translation.

Pretranslation uses the same `Arm64BlockCompiler` and four-instruction admission policy as runtime block dispatch, including the existing short-loop exception. It emits source bytes, x64 bytes, flags, and bias-relative relocation metadata without allocating executable pages or registering unwind tables. The existing cache records these blocks; completion of the reserved ART pretranslation stage attempts to publish eligible artifacts before APK execution. Successfully committed artifacts remain reusable even when later application startup fails. Session completion also saves runtime-discovered blocks; see [session completion boundaries](../architecture/native-layers.md#caching-and-session-completion).

A cache-record failure or unsupported prefix does not prevent normal runtime execution. Cache write failures or writer limits can prevent persistence. `[arm64-pretranslate]` reports attempted, compiled, reused, unsupported, and rejected entries, the entry-limit flag, and the ART or ordinary role. These counters do not prove successful disk publication, application readiness, or performance.

The dispatcher still checks owner, PC, bytes, generation, and admission policy before publishing or executing a prepared block. Warm reuse retains the normal hotness threshold unless eager admission is explicitly enabled.

Client native artifacts live under `<data-dir>/data/code_cache/stone-arm64/`, separately from ART OAT/VDEX under `<data-dir>/data/dalvik-cache/arm64/`. With the same native block and disk options enabled, the ARM64 image compiler subprocess uses `<data-dir>/data/code_cache/stone-arm64-compiler/` and flushes eligible blocks through its compiler-only exit bridge. Translation identity remains bound to the actual hosting executable, so compiler artifacts cannot be reused by Client. A standalone native pretranslation worker is not provided. This path skips OAT library loads and never persists anonymous ART JIT code. Once image ART runs, uncovered native paths still use normal runtime block compilation and interpreter fallback; its Java JIT-generated ARM64 mappings use generation-checked in-process translation.

### Validation

Follow the Debug isolation and build requirements in [building](../development/build.md#component-tests-and-fixtures). Existing checks cover different parts of the pretranslation contract:

- CTest `-R '^stone-core-arm64-compiler$'` selects the shared compiler checks.
- The [native-cache driver](../../test/windows/subsystem/cpu/arm64/cache/RunArm64Cache.ps1) prepares blocks before any execution and verifies execution in a fresh rebased process without runtime recompilation. Supply its required `-Output` directory under `bin/x64/DebugTest/`.
- The [ART core driver](../../test/windows/integration/art/RunArm64CacheCore.ps1) accepts `-Pretranslate` alongside the required `-Probe`, `-PreparedSystem`, `-Dex`, and `-Output` paths, all under `bin/x64/DebugTest/`. Use a rebuilt probe, a prepared ARM64 image, and a fresh output directory. It runs disk-disabled, cold, and warm VM/DEX/JNI checks and records whether pretranslation was requested. The disk-disabled stage does not pretranslate; the cold and warm stages enable the required native blocks and disk cache by default.

These diagnostic runs do not replace application compatibility checks or formal performance measurements.

## Native blocks and fallback

The scalar backend lowers 32-bit and 64-bit `MADD`/`MSUB`, including their `MUL`
and `MNEG` aliases, with modular arithmetic and unchanged guest NZCV. Source and
destination register overlap and the zero register retain architectural behavior.

SSE2 blocks also cover general-register `DUP`, unsigned `CMHI` for 8-bit, 16-bit
and 32-bit lanes, and valid `ADDV` byte/halfword/word reductions. Inactive lanes
and scalar result bits are cleared as required. The duplication width follows
the selector's lowest set bit; a zero selector, an unsupported width and the
reserved 64-bit arrangement retain explicit rejection. 64-bit vector comparisons
retain interpretation. The `simd-threshold-rank-loop` component benchmark checks
a dependent duplication, unsigned comparison, reduction and scalar multiply-add
chain against an independent C++ result.

The x64 block compiler also emits SSE2 byte extraction across two vectors (`EXT`) and vector `AND`, `ORR` and `EOR`. The 64-bit forms clear the upper half of the destination.

Unsigned byte rounding halving addition (`URHADD`) uses SSE2 `PAVGB`. Single-register `LD1`/`ST1` lane transfers, including replicate loads and immediate or register post-indexing, can remain inside native blocks through the existing checked memory callback. Loads preserve unaffected lanes, and mutable-code stores retain the ordinary conservative exit policy. Multiple-register structure transfers retain interpreter execution. The `simd-lane-average-loop` benchmark exercises strided loads, averaging and stores from a decoder-style pixel loop.

Video-filter blocks also cover 16-bit vector multiplication and multiply-accumulate, signed and unsigned 16-bit halving arithmetic, signed 16-bit and unsigned 8-bit min/max, and immediate shifts for 16-bit and 32-bit lanes. Unsigned 64-bit right shifts and 64-bit left shifts are supported in their valid 128-bit arrangements. Right shifts include rounding and accumulation, including shifts by the entire lane width. Signed 64-bit arithmetic right shifts retain interpreter execution.

Consecutive vector operations retain up to two destination vectors in volatile x64 SIMD registers. Eviction, scalar instructions, memory callbacks, branches, unsupported instructions and block exits publish pending values to the interpreter-owned register bank. This preserves complete state for faults and polling. The `simd-rounding-filter-loop` benchmark validates a dependent halving, rounding and clipping chain.

The interpreter handles indexed integer `MUL`, `MLA` and `MLS` for 16-bit and 32-bit lanes. The x64 block compiler emits SSE2 for the indexed 16-bit forms used by video filters. The `simd-indexed-filter-loop` benchmark measures these multiply-add and multiply-subtract operations across eight lanes. Vector and indexed `SQDMULH` and `SQRDMULH` run in the interpreter and set FPSR.QC on saturation. Halving adds and subtracts preserve the extra intermediate bit for signed and unsigned lanes.

Signed and unsigned 8-bit and 16-bit widening multiplication, multiply-add and multiply-subtract use SSE2, including upper-half forms and the 16-bit indexed operands. Signed widening addition and subtraction also run in native blocks. The `simd-byte-widen-filter-loop` and `simd-widen-filter-loop` cases check widening multiply-accumulate followed by a right shift.

Native blocks carry the complete guest register, vector, PC, SP, and NZCV state. They cover general integer operations, branches, protected memory access, and SSE2 implementations of some integer NEON operations. Unsupported instructions, host calls, dynamic mapping changes, or faults return to the interpreter. Only unfinished instructions are executed; completed side effects are not repeated.

The interpreter supports signed and unsigned rounding register shifts, including saturating forms and right shifts at or beyond the lane width. Narrowing shifts use the destination lane width and set FPSR.QC when a rounded or truncated result saturates. The vector backend includes byte population counts (`CNT`) and unsigned widening reductions (`UADDLV`) for their valid 64-bit and 128-bit arrangements. Scalar `FMOV` transfers preserve raw bits between integer and SIMD registers or between SIMD scalars, including zero-register behavior and upper-bit clearing. Both executors also support `FMOV Xd,Vn.D[1]` and `FMOV Vd.D[1],Xn`. Writing lane 1 preserves lane 0. These operations use the x64 SSE2 baseline without requiring POPCNT, SSSE3 or AVX, and leave guest NZCV and the host floating-point environment unchanged. The native-block benchmark includes a scalar-to-vector population-count loop; its result is a component measurement, not an application frame-rate claim.

The [block benchmark driver](../../test/windows/subsystem/cpu/arm64/RunArm64BlockBenchmark.ps1)
accepts `-Executable`, optional `-Configuration Debug|Release` (default Debug),
`-Rounds`, `-RunDirectory` and
`-Compare Backend|ShortVeneers|ShortCalls|LocalCache|LocalCacheCapacity|Hotness|Dynarmic|ScalarTransfers`
(default Backend). Build `stone-core-tests` in the selected configuration first.
Its executable and output must be under the matching
`bin/x64/<Configuration>Test/` tree. The driver alternates both policies across
fresh processes, disables instruction sampling, disk caching and block chaining,
validates each result and records the executable SHA-256 with every run's
measurements. `Backend` compares the interpreter against native blocks with both
short-fragment policies disabled. `ShortVeneers` and `ShortCalls` keep native
blocks enabled and compare the selected admission policy, including loops that
check the expected translated-instruction counts. These component measurements
do not establish game frame rates or application startup improvements.

An HLE call leaves condition flags unspecified by the call ABI. `MRS NZCV` can still read the executor's retained architectural snapshot so a trampoline can save and restore it with `MSR NZCV`. Conditional control flow and carry arithmetic after a host call still require flags established by guest code; the snapshot does not turn unspecified flags into a promised callee result.

The normal block hotness threshold is 64 hits, and compilation is limited to 32 instructions per block. The optional short-veneer policy lowers the four-instruction admission minimum to three only for static ELF `ADRP; ADD; BR` sequences using the same IP0 or IP1 register. The independent short-call policy lowers it to two for a 64-bit unsigned-offset `LDR` followed by `BLR` through the loaded register. Each execution reloads and validates the target through the existing memory and branch paths, including when the target register is LR. Mutable code and other short fragments retain the normal policy. Both options use the existing minimum-instruction cache key and source/identity checks; pretranslation retains its normal admission policy. Execution remains subject to the 256-instruction signal polling boundary and bounded execution deadlines. Block chaining must not extend these boundaries.

Local lookup starts with 64 buckets with four entries each and 32-bit short PC
tags. After 4096 misses in populated buckets, a long-lived executor can allocate
512 four-entry buckets on the heap. `STONE_ARM64_LOCAL_CACHE_LARGE=1` expands to
4096 buckets instead, bounded to 16384 slots. The original inline owners remain
pinned until that executor exits. Short
invocations retain their initial allocation, and growth does not increase the
recursion stack size. Allocation failure retains the initial cache. The
direct-index diagnostic mode retains its original size.

`-Compare LocalCacheCapacity` compares the default 512-bucket expansion with the
4096-bucket table in the same executable. Its collision loop verifies the result
and actual global-lookup counts. Increasing the local table does not relax
source, owner, permission, generation, flag or polling checks. Component cache
lookup improvements do not establish application startup or playback gains.

Hotness admission separately retains 4096 thread-local hints in four-way buckets, with the most recently used candidate first. Colliding hot functions can reach the existing 64-hit threshold without repeatedly erasing each other's counters. Direct-index comparison uses the same total hint storage. Hints never authorize execution: source bytes, owner, permissions and generation still pass normal block validation. The benchmark's `-Compare Hotness` mode checks a four-function collision loop, including its expected absence of native execution in direct mode.

Short tags only filter candidates. Every hit still checks the complete code owner, PC, load bias, original bytes, and mapping generation, and retains code ownership during execution. Eviction must not release code or unwind metadata still in use. The block benchmark's `-Compare LocalCache` mode alternates growth policies in the same executable. Its `local-cache-working-set` case validates an eight-block loop that conflicts in the initial cache.

Adjacent-PC reuse only reduces constants and relocation entries. Independent constants are retained if signed imm32 cannot be used safely or wraparound occurs. Indirect returns, precise fault locations, and budget semantics remain intact. Actual instruction size and page-rounded allocation size are counted separately.

## Memory access, permissions, and exceptions

The optional scalar-transfer lowering prepares effective addresses and store
values in generated code for 32-bit and 64-bit loads/stores without writeback.
Unsigned offsets and the valid UXTW, LSL, SXTW and SXTX register extensions retain
modular address arithmetic. The callback still checks guest ownership and
permissions and performs the complete memory copy before returning. Loads publish
their register result only after that callback succeeds. Signed loads, byte and
halfword transfers, writeback forms, vector accesses and reserved extensions
retain the existing decoder. Dynamic-code stores retain their normal conservative
exit and stack-store certification rules. `-Compare ScalarTransfers` in the block
benchmark driver compares the two paths in the same executable, including an
indexed word-sum loop. Disable disk reuse for this comparison so a previously
compiled equivalent artifact cannot hide the selected lowering policy.

All generated memory accesses check ownership and permissions, distinguishing ELF, dynamic mappings, current-thread TLS, and guest stacks. Cached mapping ranges can be queried first. Cross-ELF data ownership caches recheck DataAt, TLS, RELRO, and code-page read permissions on every use; permissions and misses are not cached. Temporary unwinders use locked queries.

Before any ARM64 ELF code-read permission override has been staged in a process, code-data reads use the immutable segment flags without acquiring a shared page-permission lock. The first override publishes a permanent process-wide guard under the exclusive permission lock before changing page protection. All subsequent code-data reads use the locked page checks, including after readability is restored or an update fails. This does not change instruction-fetch permissions, execute-only behavior, cross-page bounds, RELRO or dynamic mapping validation.

`STONE_ARM64_CODE_READ_LOCK=1` forces the original shared-lock path for a diagnostic comparison in the same executable. It defaults to off and does not change permission semantics. Keep all other runtime options and application inputs fixed when comparing the two paths.

A dynamic-code stack-store proof is valid only if every write falls within the current non-executable guest stack and passes the original access checks. Writes to ordinary mappings, code, or writable code aliases end the block. A paired store invalidates the proof if either write fails these conditions. The proof cannot bypass fault, SP, or polling checks.

Generated code retains Windows unwind metadata. Executable pages and unwind tables are managed in batches, with reclamation outside the cache lock. Exceptions, implicit null checks, and suspend recovery preserve precise guest state. Exceptions must not cross generated code without unwind support.

## Persistent identity and authentication

Persistent blocks come only from static ELF files; dynamic ART JIT code is not written to disk. Source ELF, translator host, and CPU identities participate in validation. Loading rechecks source instruction ranges, bytes, relocations, and execution context. Filenames, short tags, or indexes cannot replace full identity validation.

Disk artifacts are authenticated with the current user's DPAPI. Saving reuses an authenticated file baseline; replacement by another process requires authentication and merging again. Files without stable identity are read in full. Corrupt, missing, or incompatible files fall back to in-process compilation without preventing native execution.

Publication uses atomic file replacement and flushes data. Existing read-only handles can continue reading the old file while new readers obtain the new one. If the filesystem cannot replace a file while retaining old handles, baseline handles are released and `MoveFileEx` is used; failure is reported as a save error. Saving is triggered by completed ART pretranslation or explicit execution-session completion, never by statistics output. Normal Client application completion saves eligible native blocks for both ARM64 images and the x64 image's ARM64 native bridge, before terminating APK-owned background threads.

## Lazy loading and compression

By default, registration creates a bounded pending-load record. Artifacts are opened, authenticated, and parsed only on the first block query or recording request. Each bundle attempts its initial read at most once under the cache lock; aliases share a stable record. Eager admission requires the full hint index and therefore preloads it.

Optional XPRESS Huffman compression is inside DPAPI protection. Compressed payloads are saved only when smaller. Reading authenticates first, then checks magic, version, compressed length, and expanded length, with an expansion limit of `32 MiB + 64 KiB`. After decompression, the actual size is verified before checking block format, code identity, and relocations. Raw and compressed payloads can be read and merged together.

## Limits

Disk hits, fewer dispatches, and machine-code size changes do not directly establish application speedups. Experimental options default to off and must be evaluated for the specific host, image, and workload. Dynamic ART JIT code is never persisted, and full identity, permission, fault, and polling checks always remain in effect.
