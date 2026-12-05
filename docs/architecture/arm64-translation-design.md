# ARM64-to-x64 translation architecture

Shared block emission and bounded in-process ELF export pretranslation are implemented experimentally; the independent compiler worker, OAT owner extensions, and region optimization below remain proposals. Current options and limits are documented in [ARM64 translation and native block caching](../runtime/arm64-translation-cache.md).

## Objective and scope

The translation layer supports two experimental paths on Windows x64: a complete ARM64 Android image, and an x64 image with `--enable-native-bridge` for ARM64 application libraries. The latter keeps ART, Java JIT/AOT and framework execution native x64 and translates application `.so` instructions across checked JNI/NDK boundaries. See [native bridge](../runtime/native-bridge.md) for image requirements, namespace selection and limits.

Both paths combine translation before execution, translation of new code during execution, and validated reuse across launches. Their contracts must preserve Android instruction, ABI, thread, exception, and memory behavior through the existing compatibility layers, with interpreter fallback where native lowering is unavailable. The following ARM64 OAT/JIT diagram describes the complete ARM64-image path; x64 OAT/JIT in native-bridge mode does not enter ARM64 translation.

Stone runs with the launching user's Windows permissions and does not provide a complete Android sandbox. Image versions and APKs require their own compatibility evidence. Windows ARM64 native ART, general Linux process execution, a complete Android kernel, and framework compatibility gaps are outside this translation project.

## Two compilation layers

| Layer | Input | Output | Persistence |
| --- | --- | --- | --- |
| ART APK AOT, implemented experimentally | Original APK DEX | ARM64 OAT machine code and VDEX | `<data-dir>/data/dalvik-cache/arm64/` |
| ART Java JIT, enabled automatically for ARM64 images | Hot DEX methods | ARM64 code in ART mappings | Current process only |
| Boot class path AOT, implemented experimentally | Exact system boot JAR set and Stone bootstrap | Matching ART image, target-ISA OAT code, and VDEX | Separate validated boot artifact set |
| Native block translation, implemented experimentally | ARM64 instructions | Windows x64 blocks | Memory; optional authenticated disk cache for static ELF blocks |
| Optional Dynarmic computation, implemented experimentally | Hot immutable ARM64 ELF integer prefixes | Windows x64 code with bounded exits | Thread-local memory only |
| Native pretranslation, implemented for bounded ELF export prefixes | Immutable ordinary ARM64 ELF function entries | Windows x64 blocks using the runtime block contract | Existing authenticated native block cache |
| Extended native pretranslation, proposed | Broader immutable ELF coverage, later admitted OAT code | Windows x64 blocks from a bounded worker | Versioned native translation cache |

ART AOT does not generate Windows x64 code for an ARM64 image. Its output still needs ARM64-to-x64 execution. Enabling ART JIT does not enable the native block compiler. The two layers must retain separate identities, policies, and metrics.

```mermaid
flowchart TD
    APK[Original APK DEX] --> AOT[Image dex2oat: optional ART AOT]
    APK --> ART[Image ART interpreter and Java JIT]
    AOT --> OAT[ARM64 OAT code]
    ART --> DYN[Dynamic ARM64 JIT mappings]
    ELF[Image and APK ARM64 ELF libraries] --> OWN[Loader and code ownership]
    ELF --> PRE[Bounded in-process ELF export pretranslation]
    PRE --> SAVED[Validated native artifact]
    OAT --> OWN
    DYN --> OWN
    OWN --> DISPATCH[Checked guest PC dispatch]
    DISPATCH --> SAVED
    DISPATCH --> BLOCK[In-process native block compiler]
    DISPATCH --> COMPUTE[Optional Dynarmic: static integer prefixes]
    DISPATCH --> INTERP[ARM64 interpreter]
    SAVED --> EXEC[Windows x64 execution with guest state]
    BLOCK --> EXEC
    COMPUTE --> EXEC
    EXEC --> DISPATCH
    INTERP --> DISPATCH
    EXEC --> BRIDGE[ABI, HLE, signals, and framework boundaries]
    INTERP --> BRIDGE
    ELF -. proposed broader coverage .-> WORKER[Bounded compiler worker]
    OAT -. after OAT admission support .-> WORKER
    WORKER -. proposed publication .-> SAVED
```

## Existing implementation and extension points

| Responsibility | Current source | Design consequence |
| --- | --- | --- |
| Guest execution and instruction semantics | `src/windows/subsystem/cpu/arm64/Arm64Initializer.cpp` | Remains the fallback and state owner; correctness still needs architectural tests |
| Native block emission and executable arenas | `src/windows/subsystem/cpu/arm64/Arm64BlockJit.*` | Reuse one lowering and publication contract for runtime and pretranslation |
| Shared emission and portable block metadata | `src/windows/subsystem/cpu/arm64/Arm64BlockCompiler.*` | Pure byte generation with explicit policies; runtime retains executable publication |
| Optional Dynarmic computation | `src/windows/subsystem/cpu/arm64/Arm64Dynarmic.*` | Bounded static integer execution; existing native blocks take priority, and memory, ABI and polling remain interpreter-owned |
| Bounded ELF export pretranslation | `src/windows/subsystem/loader/Arm64Pretranslation.*` | Loader validates source ownership and protection; no guest execution or executable-page publication |
| Integer leaf translation | `src/windows/subsystem/cpu/arm64/Arm64ToX64.*` | Specialized AAPCS64 leaf path; not a general binary translator |
| Block identities, admission, and serialization | `src/windows/subsystem/cpu/arm64/cache/` | Extend source ownership explicitly before admitting OAT artifacts |
| File identity, DPAPI, and atomic replacement | `src/windows/subsystem/platform/windows/Arm64CacheStorage.*` | Keep Windows storage mechanisms outside the CPU compiler |
| ELF loading, symbol scopes, and lifetimes | `src/windows/subsystem/loader/` | Discover code only after valid loading and preserve namespaces |
| ART APK AOT and image compiler hosting | `src/windows/subsystem/runtime/art/ArtAot.*`, `ArtCompilerMain.cpp` | Keep DEX compilation separate from native pretranslation |
| Image ART, JIT, and writable mounts | `src/windows/subsystem/runtime/art/ArtRuntime.*` | Coordinate options and register code ownership without changing ART method semantics |
| Native call and JNI adaptation | `src/windows/subsystem/abi/` | Retain typed bridges, thread attachment, and callback ownership |
| Launch coordination and windows | `src/windows/client/` | Own foreground progress, cancellation, and user-visible failures |

Current admission, block size, polling, and persistence limits are documented in [native blocks and fallback](../runtime/arm64-translation-cache.md#native-blocks-and-fallback). Cache capacities and format are declared in `src/windows/subsystem/cpu/arm64/cache/Arm64CacheFormat.h`.

## Image ART and framework compilation

Image ART is native ARM64 ELF code. Optional loader pretranslation prepares bounded export prefixes as x64 blocks; newly reached paths still use runtime block compilation and interpreter fallback. The [loader pretranslation policy](../runtime/arm64-translation-cache.md#pretranslation-during-loading) reserves an entry quota for the image ART runtime. Extending this to more native ART functions requires validated internal-function seeds or observed PCs and the same source, relocation, precise-exit, and ownership checks used for exported entries.

System Java framework compilation is available experimentally through `STONE_ART_BOOT_AOT=1`. The selected image compiler generates a coherent boot `.art`/OAT/VDEX set, while Java JIT remains available for uncovered methods. ARM64 boot OAT still passes through the ARM64-to-x64 layer. The default remains imageless ART startup; `--enable-aot` prepares the application APK independently. APK compilation can use a manifest-seeded startup profile with JIT for other methods; see [ART AOT](../runtime/art-aot.md).

Boot AOT binds its cache identity to the exact ordered boot class path, Stone bootstrap JAR, image compiler and dependencies, build properties, preloaded classes, image profiles, rendering selection and compiler policy. The host loads that same class path and ART checks incompatible dependencies. Generations reside under `<data-dir>/data/dalvik-cache/stone-boot/<identity>.<process>.<tick>/<isa>/`, separately from APK OAT and native x64 blocks. Native x64 executable OAT mappings retain their original addresses and use validated method metadata for GS adaptation; ARM64 native disk-cache admission remains a separate extension.

Compile in a cancellable child process with bounded resources and publish the whole artifact set only after validation. Do not serialize live Windows handles, host callbacks, TLS, or application process state into a boot image. Loading must validate guest image mappings, relocation, read/write permissions, ART private layouts, and code metadata before use. An optional invalid boot cache may fall back to the existing imageless path with a diagnostic; an explicitly requested failed compilation must report failure.

Acceptance requires execution of a known boot AOT method, actual Java JIT fallback, GC and suspension, exceptions, image relocation, stale/corrupt cache rejection, fresh-process reuse, and no Windows JVM. File creation or a VM option alone is not sufficient. Compare boot compilation cost, VM startup, first content, memory, and repeated-launch behavior separately. Native ART warming and APK startup compilation can be tested independently of boot-image preparation.

## Execution contracts

These contracts apply to the shared compiler and proposed extensions. They are maintenance requirements, not a claim that every instruction or fault path has been validated.

### Guest state and exits

Every translated entry requires a registered code owner, an exact guest PC, validated source bytes, and the current mapping generation. Track X0-X30, SP, PC, vector registers, NZCV, and the applicable FPCR/FPSR state. An implementation may keep values in host registers only while its exit metadata can reconstruct the exact guest state.

Every exit records the next guest PC, completed instruction count, and whether the current instruction committed. Unsupported instructions return to the interpreter before executing that instruction. A fault after an earlier store must not replay that store. Imports, JNI transitions, signals, and cancellation must use the same exit protocol.

Initial pretranslated units retain current block size and polling limits. Larger regions and direct links are later optimizations, each requiring precise state reconstruction, bounded polling, and owner lifetime validation. Indirect branches always validate the destination owner and current generation. No guest address becomes an unchecked Windows function pointer.

### Memory, concurrency, and generated code

Preserve checked access to ELF segments, guest heaps, dynamic mappings, TLS, and stacks. Keep read, write, and execute permissions distinct, including RELRO and writable aliases. Publish generated x64 pages as writable during construction and executable/readable after relocation, instruction-cache flush, and unwind registration. Retain code and unwind metadata until all executions release them.

Define lowering rules for acquire/release operations, exclusive accesses, barriers, unaligned accesses, and atomic widths before adding compiler support. The x64 host memory model alone is not a proof of correct ARM64 lowering. Unsupported cases leave the block and use the existing semantic path, or report an explicit unsupported operation if that path cannot implement it. Validate the interpreter independently; differential agreement alone can share a bug.

Dynamic ART code is keyed by its mapping owner and generation, with no persistent identity. Writes, permission transitions, unmap, and address reuse invalidate translations before stale code can be entered. A protocol must also cover writes through aliases and in-flight execution during invalidation. Keep conservative store exits until that protocol and its race tests pass.

### ABI, faults, and system boundaries

Preserve AAPCS64-to-Windows-x64 argument and return rules, stack alignment, varargs, structure returns, JNI references, callbacks, errno, and thread-local state through existing ABI interfaces. ELF symbol scopes and registered library namespaces remain loader responsibilities.

Maintain host-PC-to-guest-PC metadata at every faultable or externally observable point. Windows unwind registration and guest signal delivery must agree on the state at that point. Exceptions must not cross native code lacking unwind support. GC, suspension, nested callbacks, and signals must remain bounded even inside a linked native region. Library and framework stubs retain real unsupported errors; translation cannot manufacture successful Android API behavior.

## Proposed compiler worker and OAT ownership

The current implementation performs bounded in-process pretranslation of protected ordinary ELF function exports, using the same emitter as runtime dispatch. See [current configuration and limits](../runtime/arm64-translation-cache.md#pretranslation-during-loading). It keeps the existing executable-bound cache identity and authenticated publication protocol. The following worker design extends that initial scope; its cross-binary translator identity and publication contract must be implemented before using artifacts from a separate executable.

Start with a separate, cancellable Windows worker under the current user, owned by the Client's job object. Proposed target name: `StoneArm64Compiler`; this is not an existing executable or command. Keep SCM LocalSystem and the session broker out of image loading, ART, and native compilation. Reuse compiler code through a dedicated CMake target if factoring it out of `stone-host` is justified.

The first worker accepts immutable ELF sources and bounded entry seeds only. Discover seeds from validated executable segments, supported symbol metadata, and subsequently authenticated observed guest PCs. Follow direct branches only inside validated ranges; stop at indirect control flow, uncertain data/code boundaries, unsupported instructions, and resource limits. Stripped binaries remain runnable through runtime discovery. Do not linearly treat every executable segment byte as a reachable instruction or execute guest constructors to discover blocks in the worker.

Use a common decoder, lowering contract, relocation schema, and source comparison for worker and runtime blocks. A full optimizer IR or an LLVM dependency is not required for the initial worker. Introduce a shared intermediate representation only when control-flow or state optimizations justify its maintenance cost.

After static ELF pretranslation passes, add an explicit immutable OAT owner type. Admit only ART-accepted OAT executable ranges, retaining DEX checksums, boot dependencies, compiler options, and code metadata. OAT must never receive a static-ELF identity merely because it resides in a file. Until that owner contract exists, execute OAT through runtime translation without persistent native blocks.

Worker requests contain a versioned manifest with source digests, target host features, translator identity, requested seeds, and work limits. Resolve files through controlled handles or revalidate identities before publication; reject paths outside the selected image and registered application code. Do not send raw host addresses, arbitrary output paths, or executable callbacks. Cancellation, disk limits, and compiler failure leave no committed artifact. Explicitly requested pretranslation reports failure; optional cache warming may continue with runtime translation and a distinct diagnostic result.

## Proposed cache extensions

Keep native translation artifacts separate from ART APK OAT/VDEX and prepared system image resources. See [native cache identity and authentication](../runtime/arm64-translation-cache.md#persistent-identity-and-authentication) and [ART APK AOT](../runtime/art-aot.md#persistent-cache) for current paths and publication contracts. The requirements below apply to the proposed worker and additional code owners.

Extend native cache identity with source kind and digest, relative code range, translator/decoder and state-contract versions, relocation format, x64 feature requirements, and semantic options. OAT owners additionally bind the ART/DEX/boot dependencies. Source file authentication and per-entry range/byte validation are both required. Never persist host pointers, guest heap objects, or dynamic ART JIT code. DPAPI authenticates local artifacts; it does not create an application sandbox or prove compiler correctness.

Readers authenticate and parse bounded data, validate source and relocation ranges, resolve only allowed relocation kinds, register unwind information, and then publish executable memory. Keep decompression inside authentication and apply size bounds before allocation. Use writer leases, staging, flushes, and atomic replacement. If a new artifact set uses a separate identity marker, commit it last. Readers retain ownership of older artifacts during replacement.

Use a new native format version or sibling directory when the owner or block contract changes. Reject incompatible native artifacts and rebuild from source; never reinterpret version-1 payloads as a new schema. Keep valid ART OAT independent of native cache eviction. Account for pretranslated code within explicit memory, disk, entry, and compilation-work budgets; increase existing caps only after measurement. Remove abandoned stages only under validated owned cache paths.

## Policy and failure behavior

The current user interface remains `--enable-aot --enable-jit` and `runtime-features.properties`. Native block compilation and persistence remain separate experimental environment options. No new command-line option or default is introduced by this proposal. A later policy change must update Client, background launch profiles, settings where applicable, documentation, and tests.

| Event | Required outcome |
| --- | --- |
| Native cache miss, invalid artifact, or disk unavailable | Reject that artifact and use runtime compilation/interpreter |
| ART AOT explicitly requested and compilation fails | Retain compiler log and report launch failure, matching current behavior |
| Guest instruction lacks native lowering | Exit precisely and interpret; unsupported semantics still fail explicitly |
| Source, mapping generation, or permissions change | Prevent stale entry, invalidate dependent links, retain in-flight owners safely |
| Worker cancellation or crash | Job cleanup; no identity marker for incomplete output |
| App exits normally | Complete session and save eligible native blocks through existing lifecycle |
| App crashes or is forcibly terminated | No guarantee that unsaved blocks persist; no compatibility success claim |

## Prerequisites for proposed extensions

The proposed extensions depend on the following contracts and validation criteria. Keep native optimizations opt-in until application evidence and formal timing support a default change.

| Extension | Required contracts and primary owners | Acceptance evidence |
| --- | --- | --- |
| Independent ELF compiler worker | CPU, loader, Windows platform, Client: common state/relocation contract, bounded manifest, cancellation, cross-binary identity, authenticated publication | Fresh worker generates blocks before their first execution; a new Client validates and executes them; corrupt/stale output and worker failure fall back or report as specified |
| Persistent native OAT blocks | ART, loader, memory: admitted immutable OAT owner with ART/DEX/boot identity and code metadata | Actual ARM64 ART AOT method execution, Java JIT fallback, GC, suspension, exceptions, stale dependency rejection, and fresh-process reuse |
| Larger regions and dynamic-code optimizations | CPU, signals, memory: precise exits, bounded polling, generation and lifetime checks, alias invalidation | Architectural expected results and differential checks for registers, memory, faults, FP, unwind, callbacks, write aliases, unmap/reuse, and concurrent invalidation |
| Default policy changes | Client, framework, runtime: consistent foreground and background configuration and explicit failures | Identified APK/image, real first frame, input, required Android callbacks, repeated launches and normal exit; controlled repeated timing within memory and disk budgets |

Third-party compiler adoption requires a separate dependency and provenance review.

## Validation procedure

Keep executables, source copies, working directories, data, TEMP/TMP, logs, and outputs under `bin/x64/DebugTest/`. Follow [build instructions](../development/build.md) before using artifacts after code changes. Relevant existing entry points include:

- `test/windows/subsystem/cpu/arm64/`: instruction, decoding, block, and cache tests.
- CTest `stone-core-arm64-instructions`, `stone-core-arm64-compiler`, `stone-core-arm64-block`, and `stone-core-arm64-dispatch`: select from the freshly discovered Debug tests.
- `test/windows/integration/art/RunArm64CacheCore.ps1`: disk-disabled, cold, and warm native-cache runs with the same Java JIT parameters.
- `test/windows/integration/art/RunLaunch.ps1`: image/application launch driver. For ARM64 AOT artifact acceptance, pass `-EnableAot -ExpectedAotInstructionSet arm64`. Its executable OAT load check does not replace actual ARM64 AOT method-execution evidence.
- `test/windows/integration/art/RunAot.ps1`: currently an x64 probe; requires an ARM64 fixture/driver extension for this design's AOT gate.

Add behavioral tests for partial store faults, callback re-entry, FP exceptions, cross-page access, exclusive/atomic races, cache corruption, wrong source/CPU or translator identity, concurrent readers/writers, cancellation, executable-page publication failure, and retired owners. Random differential tests supplement fixed expected-result cases; they cannot replace them.

For application acceptance, use an identified arm64-v8a APK and complete ARM64 system image. Keep sample bytes and per-run identity/logs outside source control. Report preparation, VM initialization, package registration, Application/Activity execution, first content, input, and retirement separately. Do not infer a usable application screen from a startup window, an OAT file, or a cache hit. Network and server-side behavior require their own acceptance scope.

Measure image preparation, ART AOT, native pretranslation, VM creation, first content, input response, drawing, process CPU, peak memory, and cache size separately. Compare identical executables, image/APK hashes, app data, window size, compilation options, and a defined cold/warm cache state. Disable screenshots, sampling, stack capture, and per-method logs during formal timing. Record multiple runs, failures, whether a Windows JVM loaded, and normal versus forced termination. No performance or broad compatibility claim is made until those gates pass.
