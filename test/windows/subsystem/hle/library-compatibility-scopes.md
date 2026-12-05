# Library compatibility scopes

The `compatibility.scope` strings in [library-compatibility.json](library-compatibility.json) name the behaviors covered by a library record. They do not imply full library or application compatibility. The record's ABI, version, source, hash, and compatibility range still apply. `compatibility: null` means behavior verification is pending.

Use lowercase kebab-case names with a feature prefix and a short behavior name. Reuse a name only for the same coverage. Keep sample versions, execution conditions, negative cases, and limitations in the definitions below rather than lengthening the names. A translated ARM64 check remains distinct from native execution; an application check remains limited to its named sample. Names are descriptive metadata, not test selectors. The catalog checker validates the catalog structure, scope names and definitions, and optional sample hashes; it does not execute the behaviors or prove these claims.

Scope names must match `\A[a-z][a-z0-9]*(?:-[a-z0-9]+)+\z`: a feature prefix starting with a letter followed by at least one hyphen-separated lowercase alphanumeric segment. Each referenced scope must have a definition in a table row below, with the name in backticks in the first column and nonempty coverage in the second column. Definitions must use valid names and be unique across all tables. These checks run in catalog, library, and APK modes.

When adding or changing a scope, update its definition here and retain the prerequisites and limits supported by the verification evidence. Keep unsupported-path checks explicit. Do not broaden a definition merely to reuse a name.

## ART native bridge

| Scope | Verified coverage and limits |
| --- | --- |
| `art-native-bridge-jni` | Google Play API 37 x64 ART with ARM64-only JNI fixture: static lookup, RegisterNatives, integer/FP arguments, stack spills, strings, Java callback and exception, native thread GetEnv/attach/GetVersion/detach, actual PASS page and normal exit with Java AOT/JIT enabled and no Windows JVM. Namespace/import identity, invalid code/image rejection and same-thread cached JNI reuse across interpreter invocations have component coverage, including detached and foreign-thread handle rejection. CriticalNative, JNI_OnUnload, additional class loaders and arbitrary ARM64 generated code are not covered. |
| `art-native-bridge-load` | ARM64 JNI calls to the selected x64 ART's actual System.load and System.loadLibrary for an existing application library, with a missing-library UnsatisfiedLinkError preserved. No secondary class-loader namespace coverage. |
| `art-native-method-entry` | API 37 x64 ART native-method views for ARM64 JNI: reflected entry replacement changes real Java-to-native results, invalid targets are rejected without changing the live entry, and restoration succeeds. Other ART metadata and generated-code targets remain unsupported. |
| `signal-native-bridge-chain` | API 37 x64 image libsigchain with ARM64 user handlers installed: unblocked SIGUSR1 reaches translated code once, an x64 ART implicit-null invocation throws Java NullPointerException without entering the ARM64 SIGSEGV handler, and prior handlers/masks restore. Arbitrary mixed-ISA crash contexts and unwinding are outside this scope. |
| `asset-native-bridge` | API 37 x64 image AssetManager with ARM64 JNI: actual packaged bytes agree with Java, read/seek/remaining length and repeated buffer identity work, a missing asset returns null, and translated reads of a closed copied buffer fail. Directory enumeration, descriptor transfer and Surface rendering are not established by this check. |
| `native-window-bridge-references` | API 37 x64 ART with translated ARM64 imports: repeated conversion of one real software SurfaceView returns the same window with independent references; releasing one preserves acquire/dimension/release operations on the other. Final guest release rejects stale handles, and reconversion restores access. Real CPU pixels still reach the SurfaceView after hide/show and detach. Hardware/GPU presentation is outside this scope. |
| `zlib-stream-reset` | API 37 x64 image zlib used by the ARM64 adapter: incremental Adler-32, deflate finish/reset/repeat, actual inflate and uncompress round trips, LP64 compile flags, insufficient-output and invalid-stream errors. This does not claim complete zlib API coverage. |
| `zlib-gzip-file-lifetime` | Actual API 37 image gzip file creation with gzputs/gzclose, gzip header bytes, gzgets contents, EOF and rewind behavior, and closed-handle rejection through the ARM64 adapter. Paths and buffers remain checked; other gzip exports and general file policy are outside this scope. |
| `zlib-gzip-header` | API 37 x64 image deflateSetHeader through the ARM64 adapter, including LP64 gzip-header layout, extra/name/comment/header-CRC fields, updates before compression, single-byte output, retained header ownership across reset, explicit default-header replacement, image inflate round-trip and invalid-stream/non-gzip rejection. Header names and comments are bounded to 16 MiB; other header APIs remain outside this scope. |
| `math-native-bridge-binary128` | Optional original API 37 ARM64 Bionic libm with x64 ART: floorl of -(1+2^-112) returns -2 without narrowing to double, and sincosl of 2^-120 preserves the binary128 input and returns cosine 1. Real ARM64 calls use checked code owners and the fixture exits normally with x64 Java AOT/JIT and no Windows JVM. This is limited ABI/value coverage, not a full transcendental accuracy or floating-point exception suite. |
| `art-start-records` | API 37 image current-process start records: actual PID/UID/package and bootstrap/bind/presentation milestones, completion only after real presentation, caller mutation isolation and negative-limit rejection. No durable history or foreign-package coverage. |
| `art-manifest-target-sdk` | API 37 image ART receives the fixture's manifest target SDK and permits its SDK-appropriate accessible static-final object reflection. New-target restrictions and other reflection policy cases are not covered. |
| `art-bootstrap-components` | Local Service binding and normal broadcast from a stable Context during Application.attachBaseContext enqueue real image ActivityThread callbacks after Application.onCreate. Checks binding, one Service instance, unfiltered and granted-INTERNET receiver delivery, missing-permission suppression, explicit unbind/unregister and actual Service destruction. Excluded receiver/package filters, separate-process Services and receivers are not established by this fixture. |
| `art-file-observer-recovery` | API 37 x64 image FileObserver rejects a missing directory without a host exception, then delivers an actual CREATE callback after stop, directory creation and restart. Directory-backend component checks reject missing paths with ENOENT and regular files with ENOTDIR; ordinary file watching remains unsupported. |
| `art-traffic-stats-unavailable` | API 37 image TrafficStats is initialized before application attachment. The JNI fixture observes empty cellular-interface sums and UNSUPPORTED for total, current-UID and missing-interface counters. No host accounting, fabricated byte counts or network-statistics sessions are supplied. |
| `art-debug-native-heap` | API 37 image Debug JNI returns positive native heap size and allocated bytes, and nonnegative free bytes, through Windows CRT heap snapshots. Backend tests check real allocation accounting and nondecreasing observed footprint. Counts include Stone's native host allocations; heap size is the maximum sampled footprint, not an unsampled historical peak. Full MemoryInfo/PSS/RSS/procfs attribution is outside this scope. |
| `art-absent-provider` | The current package/user's image ContentResolver query of an authority absent from installed enabled providers returns Android's normal null result. Existing but unpublished providers and remote provider startup remain unsupported. |
| `zlib-bridge-mmkv-crc32` | API 37 x64 image zlib loaded through the immutable ART reader for ARM64 TapTap MMKV startup CRC writes. Covers provider selection and translated calls without using an x64 ELF as an ARM64 dependency; no complete MMKV or zlib compatibility claim. |
| `mmkv-bridge-startup` | TapTap 2.96.17-rel#100300 ARM64 MMKV on x64 ART: JNI initialization, mapped storage creation/loading and CRC/sequence writes before the app's first frame. Limited to startup storage behavior, not the complete MMKV API. |
| `bitmap-native-bridge` | API 37 x64 image Bitmap NDK functions called by ARM64 JNI: getInfo, actual RGBA pixel reads/writes across separate JNI calls, Java pixel coherence, null Bitmap and unmatched-unlock rejection. Successful locks retain Java ownership and bound translated access to the locked span; hardware Bitmap locking and other NDK Bitmap exports are outside this scope. |
| `native-bridge-taptap-home` | TapTap 2.96.17-rel#100300 with AOSP API 37 x64 revision 6, ARM64 application JNI/native image pipeline and JPEG transcoder, x64 Java startup AOT/JIT, software rendering and image WebView 145. Verifies privacy-policy text, actual home and ranking artwork, scrolling, tab navigation and more than five minutes of continued home operation without fatal exceptions or SIGKILL. Scalar SHL boundary/alias/high-bit/status semantics have component coverage. Login, downloads, game execution and unrelated SDK APIs are outside this scope. |

## Native buffers, media, and NDK bridges

| Scope | Verified coverage and limits |
| --- | --- |
| `gralloc-rgba-readback` | Image HWUI RGBA allocation through D3D11 and CPU readback. |
| `gralloc-allocation-rejection` | Rejection of protected and layered allocations; CPU-write allocations require the TextureView option. |
| `gralloc-rgba-upload` | With STONE_ART_TEXTURE_VIEWS=1, Canvas and decoded-video CPU writes reach the D3D11 texture consumed by actual image TextureView/HWUI. |
| `textureview-image-video` | With STONE_ART_TEXTURE_VIEWS=1, real image TextureView surface/frame/detach callbacks, Canvas red/blue pixels, MediaPlayer video completion and bounded release, and 24 decoded 1080p MediaCodec frames through the HWUI window. |
| `ndk-image-window-cpu` | Selected-image NativeWindow format, geometry, CPU lock/post and bounded-dequeue adaptation used by MediaPlayer and MediaCodec TextureView output. |
| `bufferqueue-local-producer-consumer` | Process-local ImageReader HWUI producer and consumer. |
| `bufferqueue-local-identity` | Local caller PID and application UID. |
| `eglimage-texture-consumption` | Native EGLImage texture consumption. |
| `ndk-buffer-ownership` | Image NativeWindow and HardwareBuffer ownership across gralloc and EGLImage. |
| `pthread-cond-notifications` | HLE condition notifications across signal-poll deadlines. |
| `local-abstract-bind` | API 37 x64 image LocalServerSocket JNI: abstract listener creation, duplicate-name rejection, close and rebind. Native HLE coverage includes SO_REUSEADDR default/normalization, invalid option buffers, accepted-socket inheritance, exclusive cross-process names, stream bytes and final-descriptor lifetime. Java LocalSocket stream I/O, timeout options, filesystem names and descriptor/credential passing on named connections are outside this scope. |
| `mmap-page-reservations` | Private x64/ARM64 page-aligned hints within Windows allocation units, bounded low-address fallback without overwriting host pages, prefix and interior unmaps, retained tails and final allocation release. Partial file-view unmapping and partial adapted OAT code unmapping are outside this scope. |
| `mmap-x64-shared-ring` | Native x64 shared command-ring aliases at 4 KiB and 64 KiB sizes, created from anonymous reservations or already mapped local shared files, including memfd files with executable mode bits but data-only views. Covers bidirectional wrap-boundary coherence, invalid-descriptor rejection, no-access mapping and remapping with later read/write protection, descriptor closure while aliases remain live, and complete release. Initially executable views, partial shared-view release and arbitrary host replacement are outside this scope. |
| `mkdir-trailing-separators` | Native x64 Bionic mkdir/mkdirat create a final directory with one or several trailing POSIX separators, including directory-relative mkdirat under an application-owned shared-storage subtree. Duplicate creation retains EEXIST; missing parents, regular-file ancestors, null paths and attempts to escape into another package retain their errors without creating directories. Permission modes and complete POSIX path conformance are outside this scope. |
| `proc-logical-cpu` | Google Play API 37 x64 image ART reads the startup logical processor inventory from `/proc/cpuinfo` and present/possible/online CPU lists through Java file APIs. Processor indexes and list ranges agree with Java Runtime's actual Windows logical processor count; write opens on the lists return EROFS. ARM hardware identity/features, live hotplug and general procfs behavior are outside this scope. |
| `proc-host-memory-total` | Google Play API 37 x64 image ART reads native MemTotal matching Service-backed ActivityManager total physical memory. Before publishing a Service sample, the native file remains unavailable with ENOENT. Guest write opens on cpuinfo and meminfo return EROFS; native component coverage exercises processor-directory publication during concurrent reads. Live available memory, swap and other Linux kernel counters are outside this scope. |
| `memory-byte-search` | ARM64 callers through the Windows Bionic adapter exercise memchr/memrchr first/last matches, binary zeroes, unsigned-byte search conversion, subranges, absent bytes and zero lengths without input access. Unowned, overlong, out-of-bounds and freed spans are rejected. This is adapter coverage, not complete original libc execution or application acceptance. |
| `time-locale-format` | Native x64 and translated ARM64 strftime_l through the Windows Bionic adapter: C-locale leap-day calendar fields, weekday/month names, returned length, output guards, unchanged input, insufficient space and zero-length output. Translated calls reject unknown locale handles and invalid guest format/calendar/output spans. Android-specific format extensions, time-zone fields and complete original libc or application behavior are outside this scope. |
| `prctl-thread-name` | Windows Bionic PR_SET_NAME/PR_GET_NAME through native x64 and translated ARM64 imports and syscall dispatch. Covers fifteen-byte truncation, raw byte preservation across a split UTF-8 sequence, pthread getter coherence, null/invalid buffers and unsupported-control rejection. Other prctl controls remain unsupported. |
| `mmap-arm64-fixed-shared` | Translated ARM64 memfd mappings inside a trimmed 4 GiB anonymous reservation: page-aligned file offset, replacement of uncommitted placeholders and complete private commits, real bidirectional alias coherence, adjacent no-access guards, permission changes, invalid-descriptor and partial-view-unmap rejection, independent private commits and final release across all owned ranges. Arbitrary host replacement and partial shared-view release remain unsupported. |
| `surface-local-transactions` | API 37 x64 image empty SurfaceControl transactions: no callback before apply, once-only delivery, callback reentry, listener transfer on merge, discard on clear/close, repeated explicit release, invalid-owner and compositor-layer-creation rejection. Rejected parcel serialization preserves the local callback for a later apply. A sensitive fixture View detaches during normal Activity shutdown without starting native Binder. Image compositor layers, transaction parcel transport and remote presentation remain unsupported. |
| `pthread-arm64-cpu-clock` | Translated pthread_self/pthread_getcpuclockid with a checked four-byte output, an actual thread CPU clock_gettime result, surrounding-byte preservation, null-output EINVAL and invalid-thread ESRCH without changing the output. Foreign-process threads are not admitted. |
| `stdio-arm64-fwrite-checked` | Translated __fwrite_chk writes actual file contents and preserves zero-length behavior. Insufficient source bounds and unowned source buffers are rejected without advancing the file position. This does not establish complete fortified stdio coverage. |
| `codec-avc-surface-decode` | 1080p AVC synchronous and asynchronous surface decoding. |
| `codec-aac-pcm` | AAC-LC PCM frequency, end-of-stream, and flush. |
| `codec-buffer-ownership` | Codec buffer ownership and native frame storage. |
| `codec-hevc-playback` | HEVC Main software surface playback in Ani 6.4.1, checked by the user. |
| `gles-active-reflection` | Seven-argument active attribute and uniform reflection. |
| `gles-external-texture` | External OES texture shader pixels and transform. |
| `shared-memory-mappings` | Java shared-memory creation, size, coherent mappings, and write seal. |
| `memfd-link-identity` | memfd descriptor link identity. |
| `bitmap-ndk-info` | ART NDK bitmap information. |
| `bitmap-null-argument` | Bitmap null-argument handling. |
| `bitmap-rgba-lock` | RGBA bitmap lock, write, and unlock. |
| `bitmap-java-coherence` | Java pixel coherence. |
| `assets-ndk-buffer` | ART NDK asset buffer access. |
| `assets-read-seek` | Asset read, seek, length, and remaining length. |
| `assets-directory-rewind` | Asset directory rewind. |
| `assets-uncompressed-fd` | Uncompressed asset file descriptor and pread. |
| `configuration-density-screen` | Configuration density and screen dimensions in dp. |
| `looper-callback-batch` | HLE looper ready-callback batches. |
| `looper-socket-readiness` | HLE looper socket readiness. |
| `looper-callback-replacement` | HLE looper callback registration replacement. |
| `ndk-buffer-provider-precedence` | Direct NDK window/buffer provider precedence over image dependencies. |
| `signal-symbol-lookup` | libc signal symbol lookup. |
| `signal-user-handler` | sigaction64 user handler. |
| `signal-x64-fault-context` | x64 mmap SIGSEGV context. |
| `signal-callback-mask` | Repeated signal callbacks and mask restoration. |

## ART and Java core

| Scope | Verified coverage and limits |
| --- | --- |
| `art-vm-startup` | VM startup with an uninitialized narrow host environment. |
| `art-nterp` | nterp interpreter. |
| `art-dex-execution` | Original DEX execution. |
| `art-jni-callbacks` | JNI callbacks. |
| `art-managed-threads` | Managed threads. |
| `art-crc32` | CRC32. |
| `art-sha256` | SHA-256. |
| `art-exceptions` | Exceptions. |
| `art-field-null-checks` | Implicit field null checks. |
| `art-virtual-null-checks` | Implicit virtual-call null checks. |
| `art-gc` | Garbage collection. |
| `art-file-io` | Guest file I/O. |
| `handler-dispatch` | Handler behavior. |
| `application-context` | Application context. |
| `content-providers` | Content providers. |
| `activity-lifecycle` | Activity lifecycle. |
| `art-software-dashboard` | Software dashboard. |
| `view-attachment` | View attachment. |
| `input-mouse-click-cancel` | Mouse click and cancel. |
| `window-loop-redraw` | Live window loop and redraw. |
| `art-jit-x64-publication` | Experimental x64 Java JIT publication with GS/TLS adaptation. Component checks cover scratch-register and flags preservation through forced Windows FS recovery, wide/narrow stack operands and the SysV red zone, plus original CALL return PCs and tail transfers. |
| `art-jit-callbacks-runtime` | JIT-compiled JNI callbacks, managed threads, GC, and catch handlers. |
| `art-jit-switch-literals` | JIT-compiled packed-switch and trailing literals. |
| `art-jit-fdroid-ui` | F-Droid 2.0.3 navigation, search input, and details under JIT. |
| `process-thread-priority` | Query and update priority of the current process thread. |
| `handler-thread-lifecycle` | HandlerThread startup and exit at priorities -2 and 0. |
| `process-self-signals` | Signal 0 and SIGKILL for the current process. |
| `art-arm64-dex-jni` | Translated ARM64 original DEX, JNI, and string regions. |
| `art-arm64-jit-methods` | Translated ARM64 default Java JIT, limited to three methods. |
| `art-arm64-jit-runtime` | Translated ARM64 JIT managed threads, GC, and exception recovery. |
| `art-arm64-null-recovery` | Translated ARM64 implicit field and virtual-call null recovery. |
| `process-arm64-thread-priority` | Translated ARM64 query and update of current process thread priority. |
| `handler-arm64-thread-lifecycle` | Translated ARM64 HandlerThread startup and exit at priorities -2 and 0. |
| `process-arm64-self-signals` | Translated ARM64 signal 0 and SIGKILL for the current process. |
| `os-statvfs-main` | Os.statvfs on the main thread. |
| `os-statvfs-managed` | Os.statvfs on a managed thread. |
| `os-getaddrinfo-main` | Os.android_getaddrinfo for loopback on the main thread. |
| `os-getaddrinfo-managed` | Os.android_getaddrinfo for loopback on a managed thread. |

## HWUI rendering

| Scope | Verified coverage and limits |
| --- | --- |
| `canvas-software-bitmap` | ART software bitmap Canvas. |
| `picture-recording-playback` | API 37 x64 image Picture construction, recording, copy dimensions and playback into a software Bitmap with checked background and rectangle pixels. Serialization, hardware Picture content and other image versions are not covered. |
| `hwui-image-reader-lifecycle` | Default HWUI ImageReader factories, hardware Canvas, and buffer lifecycle. |
| `hwui-d3d11-pixels` | Default HWUI SkiaGL/D3D11 asymmetric RGBA pixels and orientation. |
| `hwui-webview-gpu` | Default WebView HTTP, input, navigation, and 60-second HWUI GPU pixels. |
| `hwui-dxgi-composition` | Default HWUI window root and SurfaceView hardware-bitmap composition to DXGI. |
| `window-gpu-secure-resize` | GPU window secure-flag clearing and orientation resize. |
| `bitmap-region-decode` | Bitmap region decoder stream input and cropped pixels. |
| `canvas-paint-geometry` | Paint and geometry. |
| `font-fallback` | Latin, CJK, and emoji font fallback. |
| `activity-dashboard-redraw` | Activity dashboard and button redraw. |
| `bitmap-png` | PNG coverage. |
| `drawable-fdroid-vector` | F-Droid vector drawable. |
| `drawable-choice-inflation` | Animated single-choice XML inflation. |
| `drawable-animated-vector` | Animated-vector software drawing and final checked-state pixels. |
| `drawable-solid-ripple` | Solid ripple. |
| `canvas-arm64-transforms` | Translated ARM64 bitmap Canvas solid and transform pixels. |
| `canvas-arm64-shapes` | Translated ARM64 software alpha, rounded-rectangle, and gradient pixels. |
| `canvas-arm64-text` | Translated ARM64 software Latin text pixels. |
| `window-arm64-cit-redraw` | Translated ARM64 CIT software window redraw. |

## Framework and packages

| Scope | Verified coverage and limits |
| --- | --- |
| `resources-apk` | APK resources. |
| `shared-memory-application` | Application shared memory. |
| `shared-memory-java-lifecycle` | Java shared-memory creation, mapping, and write seal. |
| `egl-default-display` | EGL14 default-display JNI. |
| `egl-software-window` | EGL14 software window and EGLExt presentation time. |
| `surface-texture-lifecycle` | SurfaceTexture pixels, callbacks, timestamps, and release. |
| `image-reader-lifecycle` | ImageReader factories, empty acquisition, discard, and producer-surface release. |
| `image-reader-gpu-jni` | ImageReader GPU HardwareBuffer and SyncFence JNI lifecycle. |
| `image-reader-gpu-root` | ImageReader hardware window root without CPU presentation. |
| `hwui-default-renderer` | API 37 native x64 default hardware renderer without environment opt-in. |
| `surface-cpu-hwui-rejection` | Stone CPU-surface to HWUI conversion rejection with the queue preserved. |
| `audio-strategy-offload` | Audio product strategy, media stream, and unsupported offload query. |
| `audio-logical-connection` | API 37 x64 image AudioSystem reports the Windows logical BUS address connected when PCM output is available; foreign/null BUS addresses and unexposed Android Bluetooth/wired routes are unavailable. Image AudioManager Bluetooth and wired-headset queries, including repeated queries from a joined worker thread, complete without opening image Binder. Tested with image ART Java JIT and the ARM64 native bridge enabled, with no Windows JVM. Physical Windows endpoint classification and route mutation are outside this scope. |
| `surface-software-frame-rate` | Software-surface frame-rate unsupported status, invalid arguments, and release. |
| `properties-cache` | Property cache. |
| `configuration-locale-night` | Locale and night mode. |
| `resources-rtl` | RTL resources. |
| `activity-config-recreation` | Activity recreation after configuration changes. |
| `activity-saved-state` | Saved Activity state. |
| `activity-explicit-recreation` | Explicit Activity recreation and retained state. |
| `activity-idle-purge` | ActivityThread idle resource purge. |
| `input-motion-event` | MotionEvent behavior. |
| `animation-properties` | Property animation. |
| `sqlite-java-cursor` | Java SQLite cursor. |
| `installer-filebridge-staging` | PackageInstaller FileBridge staging. |
| `installer-fsync-resume` | PackageInstaller fsync and resume. |
| `installer-session-recovery` | PackageInstaller session recovery. |
| `apk-signature-verification` | Full APK v1, v2, and v3 signature verification. |
| `apk-signing-rotation` | APK signing rotation and multiple signers. |
| `apk-archive-permissions` | APK archive parser and permission splits. |
| `package-signing-flags` | Package signing query flags. |
| `package-registry-recovery` | Installed-package registry and recovery. |
| `package-upgrade-signing` | Package upgrade signing capabilities. |
| `package-registry-publication` | Atomic package-registry publication. |
| `apk-unlink-path-reuse` | Unlinking an open APK and reusing its path. |
| `installer-session-commit` | PackageInstaller session commit. |
| `installer-confirmation` | PackageInstaller confirmation Activity. |
| `installer-status-receipts` | PackageInstaller status and receipts. |
| `installer-preapproval-recovery` | PackageInstaller preapproval and recovery. |
| `installer-preapproval-validation` | Preapproved package and localized-label validation. |
| `broadcast-local-intent` | Local broadcast and PendingIntent. |
| `package-change-broadcasts` | Package-change broadcasts. |
| `service-local-lifecycle` | Local service lifecycle and start IDs. |
| `service-local-binding` | Local service shared/null binding and rebind. |
| `service-local-foreground` | Local service foreground type and state. |
| `process-local-importance` | Local process identity and component importance. |
| `input-virtual-keyboard` | Virtual keyboard character map. |
| `window-menu-shortcut` | PhoneWindow menu shortcut. |
| `uninstall-activity-result` | Activity-result uninstall request. |
| `uninstall-confirmation` | Uninstall confirmation recreation and source identity. |
| `uninstall-durable-cleanup` | Durable uninstall and owned code/data cleanup. |
| `package-removal-broadcasts` | Package-removal broadcasts. |
| `launcher-component-state` | Installed launcher query and component state. |
| `process-apk-identity` | Managed APK process UID and data. |

## Input and cryptography

| Scope | Verified coverage and limits |
| --- | --- |
| `keymap-base-parser` | Virtual KCM base-file parser. |
| `keymap-modifiers-labels` | Key character modifiers and labels. |
| `keymap-parcel` | Key character map Parcel round trip. |
| `keymap-event-synthesis` | Key character map event synthesis. |
| `input-arm64-pointer-fields` | Translated ARM64 MotionEvent pointer fields, copy, offset, and cancel. |
| `input-arm64-motion-history` | Translated ARM64 MotionEvent batched history. |
| `input-arm64-velocity-lsq2` | Translated ARM64 VelocityTracker with explicit LSQ2. |
| `input-arm64-win32-dispatch` | Translated ARM64 Win32 mouse and modified-key dispatch. |
| `crypto-jca-sha256` | ART Conscrypt JCA SHA-256. |

## SQLite and translated native libraries

| Scope | Verified coverage and limits |
| --- | --- |
| `sqlite-query` | SQLite query. |
| `sqlite-java-persistence` | ART Java create, insert, reopen, and read. |
| `sqlite-windows-vfs` | Windows VFS. |
| `sqlite-rollback-transaction` | Rollback-journal transaction. |
| `sqlite-wal-snapshot` | WAL read snapshot and concurrent commit. |
| `sqlite-wal-writer-exclusion` | WAL competing-writer exclusion. |
| `sqlite-wal-checkpoint-locks` | WAL writer/checkpoint exclusion and nested-lock lifetime. |
| `sqlite-wal-index-growth` | WAL index growth across allocation granularity. |
| `sqlite-wal-process-locks` | WAL cross-process snapshot and lock ownership. |
| `sqlite-wal-read-only` | WAL read-only connection. |
| `sqlite-wal-truncate` | WAL truncate checkpoint. |
| `sqlite-wal-crash-recovery` | WAL crash recovery for committed and uncommitted frames. |
| `sqlite-java-wal-persistence` | ART Java WAL-mode snapshot and persistence after reopen. |
| `zlib-guest-arm64-crc32` | ARM64 guest CRC32; attached to the x86_64 library record. |
| `zlib-arm64-adler32` | Translated image Adler-32. |
| `zlib-adler32-boundaries` | Adler-32 vector boundaries and incremental input. |
| `zlib-arm64-crc32-vector` | Translated image CRC32 with a nine-byte vector. |
| `native-thread-callbacks` | Callbacks across native threads. |
| `zlib-block-adler32` | Native-block Adler-32 seeds, alignments, and incremental input. |
| `math-arm64-sqrt` | Translated image sqrt with input 81. |
| `math-arm64-fault-recovery` | Translated image frexp and sigchain store-fault recovery. |
| `math-sigchain-fp-state` | Floating-point state preserved across sigchain. |
| `lz4-arm64-compress-bound` | Translated image compress bound with input 100. |

## Application libraries and WebView

| Scope | Verified coverage and limits |
| --- | --- |
| `library-startup-load` | Library loading during application startup. |
| `library-app-load` | Library loading in the current application. |
| `storage-primary-listing` | Primary emulated-storage directory listing. |
| `storage-empty-xattrs` | Empty extended-attribute list. |
| `storage-inotify-ui` | inotify directory create, rename, delete, and file-count UI refresh. |
| `libretro-private-core-load` | Private core loading in the current application. |
| `libretro-angle-touch` | Chessmaster GBA ANGLE rendering and touch input. |
| `audio-shared-listening` | Shared audio checked by user listening. |
| `display-swap-pacing` | Screen swap-interval pacing. |
| `libretro-save-preview` | Quick save and software PixelCopy preview. |
| `libretro-rom-execution` | Chessmaster GBA ROM execution. |
| `libretro-touch-response` | Chessmaster touch input and CPU response. |
| `libretro-audio-listening` | Chessmaster audio checked by user listening. |
| `libretro-save-reopen` | Chessmaster quick save and reopen. |
| `ubsan-syscall-layout` | Syscall layout. |
| `webview-software-http` | Userdebug process-local renderer: HTTP, JavaScript, input, navigation, reload, scroll, and 60-second software pixels. |
| `webview-flutter-software-login` | JHenTai 8.0.18 Flutter software platform-view login-page rendering. |
| `webview-hwui-http` | API 37 userdebug WebView: HTTP, input, navigation, and 60-second HWUI GPU pixels. |
| `webview-flutter-hwui-login` | JHenTai 8.0.18 Flutter HWUI/D3D11 hardware platform-view login-page rendering. |
| `webview-flutter-dxgi-login` | JHenTai 8.0.18 final DXGI window login page with zero CPU presentation and readbacks. |
| `webview-gpu-root-resize` | GPU-root WebView 60-second pixels, secure flag, and orientation resize. |
| `webview-cit` | WebView CIT coverage. |
| `library-load` | Library loading only. |
| `il2cpp-metadata` | IL2CPP metadata coverage. |
| `opensl-engine-init` | OpenSL engine initialization. |
| `codec-vp9-reference` | VP9 reference-clip decoding. |
| `flutter-webview-release` | WebView entry/return and window release without native access violations; HWUI rendering unsupported in this check. |
| `flutter-software-webview-login` | Official software renderer platform-view login-page pixels with AOSP 37 WebView 145 process-local renderer. |
| `flutter-hwui-webview-login` | API 37 HWUI/D3D11 ImageReader native EGLImage platform-WebView login page. |
| `flutter-hardware-launch-exit` | Repeated hardware launches and normal exit without a host JVM. |
| `flutter-dxgi-presentation` | API 37 Flutter SurfaceView/HWUI-root DXGI window with zero CPU presentation and readbacks. |
| `flutter-default-opengl` | Default OpenGL Flutter renderer without environment opt-in. |
