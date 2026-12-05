# Experimental ARM64 native bridge

`StoneClient --enable-native-bridge` permits ARM64 application libraries with an x86_64 Android image on Windows x64. ART, framework Java, Java JIT/AOT and image system libraries execute as x64. Application ARM64 instructions use Stone's ARM64 executor. This path requires no ARM64 system image or Windows JVM.

## Selection and compilation

Combine the option with an explicit application launch and a complete x86_64 system image:

```powershell
.\StoneClient.exe --apk C:\APKs\application-arm64.apk --system-image C:\Images\system-x86_64.img --data-dir C:\StoneData\bridge --enable-native-bridge --enable-aot --enable-jit
```

The option applies to that Client launch and is not saved in `runtime-features.properties`. It is rejected for package-management commands and non-x64 images. Service activations, secondary processes and later background wakeups do not inherit this explicit launch option.

If an APK contains x86_64 libraries, they remain preferred. An ARM64-only APK selects `lib/arm64-v8a/` when the bridge is enabled. Java-only applications remain native x64. The image's reported primary ABI stays x86_64; its supported ABI lists also include arm64-v8a for APK loaders that inspect `Build.SUPPORTED_ABIS`. APK contents, ZIP entry digests, extracted-library checks, read-only publication and private-directory authorization remain in effect.

`--enable-aot` uses the x64 image compiler. APK OAT/VDEX reside under `<data-dir>/data/dalvik-cache/x86_64/`; optional [boot AOT](art-aot.md#experimental-boot-image-preparation) also uses x64. [Startup compilation](art-aot.md#startup-compilation) and Java JIT remain separately selectable. ARM64 native blocks have independent [executor and disk-cache options](arm64-translation-cache.md), including `STONE_ARM64_BLOCK_JIT=1`; enabling Java JIT alone does not enable that block compiler.

## Loading and JNI

Runtime and translated application libraries have separate namespaces and ISA policies. ARM64 dependencies resolve to APK-provided ARM64 libraries or typed NDK/HLE bindings. The loader never treats x64 image libraries as ARM64 dependencies. Private paths retain their full identity and Windows extended-path handling.

After an application loads a private ARM64 library by path, later dependencies and bare-name `dlopen` requests in the same namespace can reuse its declared ELF `DT_SONAME`. Explicit private paths retain distinct identities even when two files declare the same name.

Program-header enumeration keeps ARM64 modules out of x64 unwinder callbacks and x64 modules out of ARM64 enumeration. Native system-image providers also resolve their imports in the x64 runtime context. A process-wide limit of 512 loaded Android ELF objects applies across the image and application namespaces.

The selected ART must provide `NativeBridgeGetTrampoline2`, `NativeBridgeGetTrampolineForFunctionPointer` and `NativeBridgeIsNativeBridgeFunctionPointer`. Initialization rejects an image without these entry points. Static JNI lookup and dynamic `RegisterNatives` use ART's actual method shorty and calling type to create a SysV x64 to AAPCS64 adapter. Integer and floating-point register banks and stack spills are handled independently.

ARM64 `long double` uses binary128 and cannot be forwarded to Windows double or the x64 image's 80-bit ABI. Applications importing `floorl`, `sincosl`, or `fmaxl` can explicitly supply an original ARM64 Bionic `libm.so` through `STONE_NATIVE_BRIDGE_ARM64_LIBM`. Stone snapshots the file, validates its architecture, required exports and platform dependencies, then translates that library in the ARM64 namespace. The selected x64 system image and its files remain unchanged; the compatibility provider has the separate internal identity `/stone/native-bridge/arm64/libm.so`. No ARM64 Java runtime is loaded. A missing or invalid required provider fails explicitly; Stone does not bundle this library or acquire an ARM64 image automatically.

Translated JNI accesses the same x64 ART objects through checked guest handles and a Win64 proxy for the image's JNI tables. JNI calls return through the image ABI adapter; Java objects are not copied into a second VM. VM thread attachment and JNI exception state belong to that ART instance. A callback or TLS destructor can reuse its own thread's cached JNI environment across interpreter invocations while the thread remains attached; this queries ART's existing attachment and does not attach implicitly. Detached and foreign-thread handles are rejected. Published adapters and their metadata remain alive through native TLS cleanup.

`GetSuperclass` and `IsAssignableFrom` use the selected image's class hierarchy, including interfaces and arrays. Both validate that supplied handles refer to Java Class objects before entering ART; the root Object class retains JNI's null superclass result.

`SetObjectField` and `SetStaticObjectField` write through ART after validating the field ID, its receiver, and the supplied reference. For a non-null value, the bridge checks assignability against the reflected field's type, including array types from the declaring class loader.

`GetStringUTFChars` follows ART's nullable-string behavior: a null string returns a null pointer without changing `isCopy` or creating an exception. Non-null inputs retain handle and Java String type validation; successful copied buffers require balanced release.

JNI `MonitorEnter` and `MonitorExit` use the selected image's actual object monitors, preserving thread ownership and reentrant entry counts. Exit remains available while a Java exception is pending; entry with a pending exception returns `JNI_ERR`. Null and unrecognized object handles are rejected before entering ART. A monitor must be balanced with JNI exit calls rather than Java `monitorexit` instructions.

Translated `memchr` and `memrchr` search validated guest byte spans, including binary zeroes and unsigned-byte conversion of the search value. Zero-length searches return null without dereferencing the input. Unowned or out-of-range spans and searches larger than `UINT_MAX` are rejected by the executor.

Translated `strndup` stops at the first null byte or the supplied byte limit. The caller owns the null-terminated copy and releases it with guest `free`.

Translated `alphasort` and `alphasort64` compare directory-entry names using Bionic's byte ordering. Both pointer arguments, the entry pointers they contain, and the null-terminated names must refer to readable guest memory. Names are bounded by the Android `dirent` name field.

Translated `scandir` and `scandir64` enumerate through the authorized directory backend. Optional ARM64 filter and comparison callbacks receive checked guest entries and entry pointers; imported `alphasort` comparators use the same byte ordering. Successful results contain independently allocated guest entries and a guest pointer array, all released with guest `free`. An empty selection returns zero and a null array. Errors leave the output unchanged and release temporary allocations; successful calls preserve the incoming `errno`.

Translated `fnmatch` validates both guest strings and uses the POSIX filename matcher, retaining Android wildcard, bracket, escape, pathname, leading-period and case-folding flags.

Translated `fallocate`, `fallocate64`, `posix_fallocate`, and `posix_fallocate64` use the Windows file-allocation backend with signed 64-bit ranges. Ordinary allocation extends the file as needed, preserves existing bytes and the descriptor position, and returns real allocation errors. Nonzero `fallocate` modes remain unsupported. The POSIX variants return an error number without changing `errno`.

Translated `creat` uses the same authorized path backend as `open`, creating a write-only file or truncating an existing file. `fork`, `vfork`, `timer_create`, `timer_delete`, and `timer_settime` return `-1` with Android `ENOSYS`; no child process or POSIX timer is created.

The ARM64 `lrint` import rounds a double using the guest floating-point rounding mode and returns an Android LP64 integer. The bridge records invalid and inexact conversions in the guest floating-point status register.

The ARM64 `ilogb` import returns the unbiased binary exponent of a double, including subnormal inputs. Zero returns Bionic's `FP_ILOGB0`, and infinity and NaN return `INT_MAX`.

Translated `atof` and `strtod` return a double in the guest floating-point register. Only `strtod` accepts an end-pointer argument.

Translated `strftime_l` formats the Android calendar fields through the Windows CRT with a locale created by the bridge's `newlocale`. The adapter validates the locale handle, format, calendar structure and writable output span. C-locale calendar formatting and insufficient-buffer results are covered; Android-specific format extensions and time-zone fields are not established by this path.

The Bionic `pause` import waits with the calling thread's signal mask in effect. After a signal handler runs, the call returns -1 with `EINTR`.

Bionic `madvise` accepts a contiguous guest range spanning reservations split by earlier `mprotect` calls. Discarding private anonymous pages preserves reserved holes and restores the original access of committed pages. A gap in the guest mapping returns `ENOMEM`.

Translated `isatty` recognizes Windows console descriptors. Redirected log files and pipes report `ENOTTY`, and invalid descriptors report `EBADF`.

The translated Bionic `__strncpy_chk2` checks both object bounds. A short terminated source is padded to the requested destination length, and an unterminated source can be copied up to its declared size.

Translated `strcasestr` searches guest strings with ASCII case folding and returns a pointer into the original guest buffer. String imports scan validated memory ranges and handle a terminator at the last readable byte. Length queries scan without copying and honor the guest object or caller-supplied bound, including strings larger than 1 MiB. JNI `NewStringUTF` also accepts long, terminated guest strings. Path-based `truncate` and `truncate64` use the same guest filesystem access checks and signed 64-bit lengths as the image-native implementations. Translated `sched_getaffinity` reports the processor-group mask of the owning Windows thread through a validated guest buffer.

An ARM64 library may import the Bionic regex functions `regcomp`, `regexec`, and `regfree`. Calling any of them reports an unsupported import by name.

For translated native methods already bound to a bridge adapter, `Executable.artMethod` can expose a bounded 32-byte method view. Its layout is accepted only when the selected image's native entry and access flags match that adapter and the reflected method. The view presents the ARM64 entry; it does not grant access to writable x64 ART storage. JNI entry replacement is validated and published through the image's `RegisterNatives` at JNI transitions and native return. Invalid code owners or changes to other metadata are rejected, and unpublished view changes are restored. Known JNI dispatch tokens bypass import-symbol and ELF-owner searches; JNI handle checks, return-target validation and exception propagation remain in effect. With no published views, JNI transitions skip the commit scan without acquiring the loader lock. Once a view exists, the original validation and rollback remain in effect. Up to 4096 views retain their declaring classes until VM destruction. Other private ART layouts and arbitrary metadata writes remain unsupported.

The Bitmap NDK bridge forwards `AndroidBitmap_getInfo`, `AndroidBitmap_lockPixels` and `AndroidBitmap_unlockPixels` to the selected x64 image. Successful locks retain the Bitmap and admit its actual pixel span to translated memory access until balanced unlock, including across JNI calls. Null parameters and unmatched unlocks return NDK errors. Pixel locks are bounded to 512 MiB each and 4096 simultaneous locks; hardware Bitmap pixel access and other Bitmap NDK exports are unsupported by this bridge.

The asset bridge uses the selected image's Java AssetManager and NDK asset implementation. It retains Java manager ownership, tracks opaque asset handles and supplies a bounded, read-only ARM64 copy of each requested asset buffer until close. Resource names, contents and cursor operations come from the real APK; a missing asset remains missing. Copied buffers are limited to 512 MiB, with up to 4096 retained manager identities per process. Surface conversion uses the existing image/Windows Surface adapter and retains its rendering limits.

Each successful `ANativeWindow_fromSurface` conversion retains an independent native-window reference, even when repeated conversions return the same pointer. Releasing one conversion preserves the others; explicit acquire/release calls share that accounting. After the final guest reference is released, further window operations require a new conversion. Unknown handles and reference-count overflow are rejected before calling the host adapter.

ARM64 anonymous `PROT_NONE` reservations retain Windows placeholders. Within an owned reservation, page-aligned `MAP_SHARED | MAP_FIXED` file mappings replace an isolated placeholder with a real section view, preserving coherence with other mappings of the file. Private fixed mappings and `mprotect` can commit separate parts of the same reservation; a complete private allocation created from a placeholder can subsequently be replaced by a shared view. Unmapping the complete contiguous reservation releases its placeholder, private and shared ranges. Partial unmapping of a shared placeholder view, replacement of unrelated host memory and arbitrary replacement of an existing private allocation remain unsupported.

Translated `sigaction` registrations pass through the selected x64 image's `libsigchain`, preserving ART's first handling of implicit null checks and suspension faults. ARM64 user handlers receive an ABI adapter, with translated code ownership checked before registration. A handler running after an x64 interruption cannot redirect execution to an ARM64 machine context. This does not provide arbitrary cross-ISA crash unwinding or mixed native context recovery.

WebView remains an x64 image provider with its own registered class loader. Applications that display WebView content need a complete eligible provider in the selected image; a placeholder APK cannot display that content. On supported `userdebug`/`eng` images, the existing process-local renderer policy also applies when application libraries use ARM64 translation. See [WebView selection and loading](art.md#webview-provider-selection-and-loading).

`[native-bridge]` reports bridge initialization and selection of an ARM64 application namespace. These messages establish configuration, not application compatibility. Acceptance requires actual translated native results, Java callbacks and exceptions, thread behavior, frame content and normal process exit.

## Limits

This option is experimental. Additional application class-loader namespaces, ARM32, other guest ISAs, cross-ISA C++ private objects, direct use of ARM64 libart internals, and arbitrary ARM64 generated-code ownership are unsupported. A missing dependency, unsupported import or invalid code owner fails explicitly. Public JNI/NDK adaptation does not supply a complete Android framework, service environment or sandbox. Verify each application and image separately.
