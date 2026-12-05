# Stone native compatibility layers

The Android compatibility subsystem for Windows is under `src/windows/subsystem/`. It is compiled into the shared `stone-host` target and used by Client and the ART compiler. Service does not load ART.

| Directory | Responsibilities and boundaries |
| --- | --- |
| `loader` | ELF mapping, relocation, TLS, permissions, and symbol metadata in `ElfImage`; Android loading coordination, namespaces, handles, dependencies, and symbol scope |
| `cpu/arm64` | Instruction interpretation, leaf-function translation, block compilation, hotness, local indexes, chaining, budgets, and execution statistics |
| `cpu/arm64/cache` | Persistent artifact formats, validation, source association, admission, capacity, and merge policies; executable blocks in memory are managed by `Arm64BlockJit` |
| `abi` | Android/Windows call descriptions, assembly entry points, typed imports, callbacks, JNI tables, signatures, and class-loader JNI integration; `abi/x64` contains TLS instruction encoding and trampolines |
| `hle/system`, `hle/external` | Host implementations for system and third-party libraries; no arbitrary ARM64 instruction execution |
| `runtime/art` | VM creation and shutdown, ART JNI, Java JIT/AOT, and GS scanning, patch ownership, and publication checks for ART ELF/OAT/JIT methods |
| `framework` | Android framework registration, application and Activity lifecycle, Parcel, audio, Surface, notifications, and process semantics |
| `memory` | Guest heap ownership, free generations, range queries, and mapping permission/code-generation query interfaces |
| `signals` | Android signal layouts, ARM64 signal frames, x64 TLS fault recovery, and Windows exception entry points |
| `platform/windows` | DPAPI, file locks and identity, atomic publication, Windows path boundaries, allocation and executable memory, and native settings confirmation |
| `filesystem` | Android paths, read-only prepared system files, writable data mounts, and shared-storage access checks |

Shared Windows audio, graphics, file, and Shell operations belong to `src/windows/host`. Protocols and snapshots belong to `src/windows/ipc`. Client owns launch coordination; Service owns host sampling and notification queues. `platform/windows` provides in-process platform implementations. Cross-process access must use Service's asynchronous snapshots or restricted IPC.

## Loading, exports, and ABI

`SystemLibraryRegistry` manages module order, dynamic availability, path aliases, and context-aware queries. Symbol selection proceeds through ART's `libandroid` and public `libnativewindow` framework adaptation, special ARM64 exports (including libc data, libm fenv, logging, configuration, and media), module host queries, and ARM64 libc function fallback. Loading coordination registers ARM64 import names with nonzero addresses. Queries must distinguish data symbols, indirect resolvers, and specialized call bridges; they cannot be reduced to a context-free function-address table.

`AndroidSymbolResolver` preserves global scope, breadth-first dependency order, image logging policy, and Bionic unwind fallback. Public NativeWindow and HardwareBuffer imports from a direct host `libandroid.so` dependency take precedence over image dependency exports, preserving the host handle ABI even when image libjnigraphics/HWUI is also linked. Consumers with only image dependencies retain image providers. `AndroidLibraries` owns a single process state and recursive loading lock. `AndroidCallBridge`, `LibraryJni`, `LibraryIntegration`, `Arm64LibraryBridge`, and exception entry points cooperate through private `AndroidLibraryState`, without duplicating namespaces, JNI registration records, or code publication generations.

`AndroidLoadedImage` coordinates Android loading. It joins the ARM64 cache after `ElfImage` construction succeeds and unregisters before the base class releases mappings. Failed staged loads use the same destruction path. Generic `ElfImage` neither registers caches nor implicitly participates in persistent caching. Coordination objects are held by their actual type and must not be deleted through the `ElfImage` base, which has no virtual destructor.

The experimental [native bridge](../runtime/native-bridge.md) keeps x64 ART in the runtime namespace and ARM64 application libraries in a separate namespace. ISA selection, HLE import identity, initializers, code ownership and callbacks use the owning library or namespace. JNI adapters connect SysV x64 ART calls to AAPCS64 execution; the VM's JNI ABI remains x64 even while an ARM64 application callback is active.

## Caching and session completion

`Arm64CacheFormat` handles little-endian encoding, length/flag/relocation validation, and serialization. `Arm64BlockCache` manages static ELF source associations, source instruction byte comparisons, admission hints, memory/disk capacity, dirty state, and merging. `Arm64CacheStorage` owns DPAPI, CPU/host identity hashes, authenticated file handles, file identity comparisons, exclusive writer leases, and atomic replacement. If the filesystem cannot replace files while retaining old handles, all baselines are released before fallback publication.

Executing blocks rechecks code identity, source instruction bytes, relocations, mapping generations, and permissions. Dynamic ART JIT mappings use a zero persistent identity; managed objects and in-process host pointers are not saved. See [ARM64 translation caching](../runtime/arm64-translation-cache.md) for experimental options.

`DumpArm64ExecutionProfile` only reads and displays statistics. Opt-in ELF pretranslation attempts to publish eligible blocks when its reserved ART stage completes, before APK execution. This uses the same authenticated cache publication path and does not mark the application's execution session complete. Explicit `FinishArm64ExecutionSession` saves dirty artifacts before printing statistics and is called at these exit boundaries:

- After `DestroyJavaVM` succeeds and main-thread TLS cleanup completes.
- Before the production Client calls `ExitProcess`.
- Before an application requests `SIGKILL` for the current process.

Normal Shutdown clears the VM, so destruction does not complete the session again. Repeated completion does not write files if the session has no new artifacts. Single-function execution and diagnostic snapshots do not trigger saving.

Faults/abort, startup failures, external forced termination, and other abnormal exits do not guarantee saving later dirty blocks. Artifacts committed by a completed pretranslation stage remain reusable. Abnormal exits may occur inside loading locks, signal recovery, or storage operations, where disk writes are not guaranteed to run.

## Memory and execution boundaries

`Arm64Initializer` manages registers, instruction budgets, signal polling, precise fault recovery, and code/stack ownership during execution. `abi/Arm64ExecutionBridge.h` defines typed loading, JNI, asset, configuration, and window bridges. JNI token/thread tables and signature parsing are provided by `abi`; LP64 signal frame layouts are defined by `signals`. The executor validates JNI references, direct buffers, and signal-return PC/SP because those checks depend on the current instruction, stack, and recovery state.

`GuestMappings` declares mapping permission and code-generation query interfaces. The Android mmap/mprotect APIs, mapping registry, and related Windows operations are implemented in `hle/system/stub-libc-bionic.cpp`. `GuestHeap` manages heap ownership, thread-local range caches, and free generations. Windows aligned allocation is implemented in `platform/windows/GuestAllocation`.

`ArtGs` determines the scannable ranges and patch lifetimes of ART ELF/OAT/JIT code. Generic instruction encoding and trampolines are under `abi/x64`; FS recovery is under `signals`; Windows allocation and publication belong to the platform implementation. ELF mini-debug reading and ART scanning share the corresponding parser implementation.

## Image libraries and host bridges

ART, the framework, and directly usable Android native libraries come from the selected image. Host bridges provide Windows file, thread, networking, signal, handle, window, and device semantics. Matching export names do not justify replacing or removing a bridge: symbol selection must preserve loading scope, ABI, ownership, and the actual calling convention.

The libc bridge initializes the host's narrow environment before exposing it to image code. Native x64 `environ`, `getenv`, `setenv`, and `unsetenv` share the CRT's live storage; ARM64 receives a guest-owned environment snapshot.

The pthread condition-variable bridge records notifications across its internal signal and clock polling intervals. A Windows timed wait can report a timeout when a notification arrives at the same deadline; the bridge checks the notification sequence before waiting again, so an untimed Android wait cannot lose that wakeup.

The thread bridge supports `prctl` thread-name set/get and their x64/AArch64 syscall forms. Names truncate to fifteen bytes, preserve their original bytes when queried through the Android APIs, and update the Windows thread description. Thread identities include creation time to prevent reused Windows thread IDs from inheriting a saved name. Other `prctl` controls remain unsupported.

Translated AArch64 code can create and arm a `CLOCK_MONOTONIC` timer through `timerfd_create` and `timerfd_settime`, using either the libc entry points or their syscall numbers. The resulting descriptor works with the Android looper and supports an eight-byte expiration read. The current backend supports one-shot use with a null `old_value`. The `timerfd_gettime` syscall returns `ENOSYS`.

Translated `getppid` returns the Windows parent process ID of the current Client. The ARM64 `sysinfo` import writes host uptime, total and available physical memory, and thread count into the caller's Android LP64 structure.

Native x64 data mappings of page-sized shared memory files use separate Windows page views. A `MAP_SHARED | MAP_FIXED` request can alias another page-aligned offset of the same owned file without replacing adjacent pages, including HWUI command-ring subranges. The section remains owned until the complete mapping is released, even after its file descriptor closes. No-access mappings and later protection changes retain the file's permission and seal checks. Initially executable mappings and files with a partial final page retain the ordinary section-view path; arbitrary host-memory replacement and partial release of these shared data mappings remain unsupported.

NDK Bitmap uses image libjnigraphics.so; assets and configuration use image libandroid.so. Stone's software image queues, NativeWindow, and HardwareBuffer cannot be mixed with image-native handles. Unconnected Java Surface/HardwareBuffer conversions fail explicitly.

The ARM64 Vulkan adapter owns guest handle validation and private GPU readback resources for software screen Surfaces. Host's VulkanSurfaceWindow owns each unshown Win32 WSI target and its message thread; it never receives application input. Successful native presentation publishes RGBA pixels to the existing Android queue, leaving Framework and Client responsible for SurfaceView composition and the Activity window. Image-owned NativeWindows remain a separate, unsupported Vulkan path. See [Vulkan software Surfaces](../android/graphics-input.md#arm64-vulkan-software-surfaces).

The native x64 API 37 HWUI adapter is selected by default from the image's API and ABI. It keeps image libui/libgui objects and reference counting in the image. Framework adapts gralloc allocation, mapping metadata, and local BufferQueue identity; Host owns D3D11 storage. Loader interposes only the relevant image-library symbols and checks writable image data when initializing their allocator singletons. EGL bridges image-native buffers separately from Stone CPU queues. Java composes hardware producer buffers into an image-owned HWUI root target, and Framework passes its retained D3D11 storage to Client. Client owns HWND dispatch, capture policy, and input dimensions; Host's DxgiPresenter owns the same-device swap chain and GPU copy on that window's thread. Normal hardware presentation does not map staging textures or build CPU pixel arrays. See [hardware rendering limits](../android/graphics-input.md#hwui-hardware-rendering).

Windows x64 thread-state recovery accepts only registered FS/GS recovery points and preserves registers, flags, return PC, and code lifetime. ART scanning and the signal layer jointly maintain the boundaries between image code, dynamic JIT code, and fault mappings.
