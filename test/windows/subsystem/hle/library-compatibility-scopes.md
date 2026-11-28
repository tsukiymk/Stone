# Library compatibility scopes

The `compatibility.scope` strings in [library-compatibility.json](library-compatibility.json) name the behaviors covered by a library record. They do not imply full library or application compatibility. The record's ABI, version, source, hash, and compatibility range still apply. `compatibility: null` means behavior verification is pending.

Use lowercase kebab-case names with a feature prefix and a short behavior name. Reuse a name only for the same coverage. Keep sample versions, execution conditions, negative cases, and limitations in the definitions below rather than lengthening the names. A translated ARM64 check remains distinct from native execution; an application check remains limited to its named sample. Names are descriptive metadata, not test selectors. The catalog checker validates the catalog structure, scope names and definitions, and optional sample hashes; it does not execute the behaviors or prove these claims.

Scope names must match `\A[a-z][a-z0-9]*(?:-[a-z0-9]+)+\z`: a feature prefix starting with a letter followed by at least one hyphen-separated lowercase alphanumeric segment. Each referenced scope must have a definition in a table row below, with the name in backticks in the first column and nonempty coverage in the second column. Definitions must use valid names and be unique across all tables. These checks run in catalog, library, and APK modes.

When adding or changing a scope, update its definition here and retain the prerequisites and limits supported by the verification evidence. Keep unsupported-path checks explicit. Do not broaden a definition merely to reuse a name.

## ART native bridge

| Scope | Verified coverage and limits |
| --- | --- |
| `art-native-bridge-jni` | Google Play API 37 x64 ART with ARM64-only JNI fixture: static lookup, RegisterNatives, integer/FP arguments, stack spills, strings, Java callback and exception, native thread GetEnv/attach/GetVersion/detach, actual PASS page and normal exit with Java AOT/JIT enabled and no Windows JVM. Namespace/import identity and invalid code/image rejection have component coverage. CriticalNative, JNI_OnUnload, additional class loaders and arbitrary ARM64 generated code are not covered. |
| `zlib-bridge-mmkv-crc32` | API 37 x64 image zlib loaded through the immutable ART reader for ARM64 TapTap MMKV startup CRC writes. Covers provider selection and translated calls without using an x64 ELF as an ARM64 dependency; no complete MMKV or zlib compatibility claim. |
| `mmkv-bridge-startup` | TapTap 2.96.17-rel#100300 ARM64 MMKV on x64 ART: JNI initialization, mapped storage creation/loading and CRC/sequence writes before the app's first frame. Limited to startup storage behavior, not the complete MMKV API. |
| `bitmap-native-bridge` | API 37 x64 image Bitmap NDK functions called by ARM64 JNI: getInfo, actual RGBA pixel reads/writes across separate JNI calls, Java pixel coherence, null Bitmap and unmatched-unlock rejection. Successful locks retain Java ownership and bound translated access to the locked span; hardware Bitmap locking and other NDK Bitmap exports are outside this scope. |
| `native-bridge-taptap-home` | TapTap 2.96.17-rel#100300 with AOSP API 37 x64 revision 6, ARM64 application JNI/native image pipeline and JPEG transcoder, x64 Java startup AOT/JIT, software rendering and image WebView 145. Verifies privacy-policy text, actual home and ranking artwork, scrolling, tab navigation and more than five minutes of continued home operation without fatal exceptions or SIGKILL. Scalar SHL boundary/alias/high-bit/status semantics have component coverage. Login, downloads, game execution and unrelated SDK APIs are outside this scope. |

## Native buffers, media, and NDK bridges

| Scope | Verified coverage and limits |
| --- | --- |
| `gralloc-rgba-readback` | Image HWUI RGBA allocation through D3D11 and CPU readback. |
| `gralloc-allocation-rejection` | Rejection of protected, layered, and CPU-write allocations. |
| `bufferqueue-local-producer-consumer` | Process-local ImageReader HWUI producer and consumer. |
| `bufferqueue-local-identity` | Local caller PID and application UID. |
| `eglimage-texture-consumption` | Native EGLImage texture consumption. |
| `ndk-buffer-ownership` | Image NativeWindow and HardwareBuffer ownership across gralloc and EGLImage. |
| `pthread-cond-notifications` | HLE condition notifications across signal-poll deadlines. |
| `mmap-page-reservations` | Private x64/ARM64 page-aligned hints within Windows allocation units, bounded low-address fallback without overwriting host pages, prefix and interior unmaps, retained tails and final allocation release. Partial file-view unmapping and partial adapted OAT code unmapping are outside this scope. |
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
| `art-jit-x64-publication` | Experimental x64 Java JIT publication with GS/TLS adaptation. |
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
