# Experimental ART APK AOT

On Windows x64, `--enable-aot` runs the actual `dex2oat64` from the selected x86_64 or experimental ARM64 image to generate OAT/VDEX before creating the APK PathClassLoader. The default filter is `speed`; startup compilation can use `speed-profile` as described below. Compilation is not proactively enabled by default. It does not change the APK's native ABI or select the ARM64-to-x64 native block disk cache.

## Compilation and loading

The image preparer extracts the compiler, available `profman` and their ELF dependencies from the ART APEX. The standalone `StoneArtCompiler.exe` does not load a Windows JVM and locates the tool entry point from symbols in the same file or mini debug data. Its optional `--tool profman` selects profile preparation; other tool names are rejected. Native x86_64 execution and ARM64 translation use their respective image compilers and ART implementations. They do not execute the general Bionic process entry point or provide shell/exec.

The production entry point resolves the currently registered APK and passes its actual `applicationInfo.sourceDir` to the compiler host. Compilation uses the complete boot JAR set and Stone runtime with `--class-loader-context=PCL[]`, `--compiler-filter=speed`, `--generate-debug-info`, and `--copy-dex-files=false`. DEX remains in the original APK. ART runs without a boot image unless experimental boot preparation is explicitly enabled below.

Translated ARM64 APK compilation first prepares a temporary, read-only ZIP containing the complete contiguous `classes.dex`, `classes2.dex`, and subsequent DEX set with stored compression and four-byte-aligned data offsets. The host verifies each original ZIP entry's CRC and preserves its complete bytes. `--dex-location` remains the original APK, so ART still checks its original DEX locations and checksums when accepting OAT/VDEX. The original APK stays unchanged and locked against writes during identity checking and compilation; the temporary input is also held read-only and removed with staging cleanup. Preparation allows up to 256 DEX files, 256 MiB per DEX, 512 MiB total DEX contents and a 2 GiB source APK. It rejects duplicate, missing, encrypted, corrupt or unsupported entries. This avoids executing ZIP inflation or alignment extraction in the translated compiler and does not skip ART bytecode verification. Native x64 compilation reads the original APK directly.

The ARM64 compiler uses checked guest memory for arguments, options, and output. Its termination bridge is restricted to the compiler and does not expose process exit to arbitrary libraries. Both compiler paths use a 512 MB Java heap, a 30-minute image watchdog and a 31-minute host deadline. Native x64 compilation uses two threads; translated ARM64 uses half the logical processor count, bounded to two through eight threads. The thread count participates in cache identity. Failure retains the log and does not publish a reusable artifact.

## Startup compilation

Set `STONE_ART_APK_AOT_FILTER=speed-profile` together with `--enable-aot --enable-jit` to compile startup classes and leave other methods available to JIT. Stone builds a bounded static profile from the manifest Application, selected launch Activity and alias target, and ContentProviders, with at most 64 class names. The image's `profman` resolves the classes and their methods against the actual APK and marks them hot and startup. A dumped profile must contain actual hot APK methods before compilation proceeds. This seed covers declared entry classes; it is not a measured startup trace and does not include every transitive startup dependency. ART still verifies DEX and validates the resulting artifacts.

Profile preparation uses the selected image by default and requires an image prepared with a tool version that extracts `profman`. `STONE_ART_AOT_PROFILE_SYSTEM` can select another prepared image root for profile preparation, for example a native x64 image when the APK executes through ARM64 translation. Only profile data crosses that boundary: target compilation still uses the selected ARM64 compiler and checks the profile format and DEX checksums. Profile text, filter, profile tool, native dependencies and image build properties participate in cache identity. Unsupported or empty profiles fail the AOT request.

## Persistent cache

Artifacts and locks are separated by ISA under `<data-dir>/data/dalvik-cache/x86_64` or `arm64`. Cache identity includes the ISA and SHA-256 hashes of the APK, host and image compiler, libart, all boot JARs, and OAT/VDEX artifacts.

Cross-process locks prevent concurrent publication. Compilation finishes in a separate staging directory before replacing artifacts, and identity markers are published last. Compilation failure explicitly terminates the request and retains compiler output. A Windows Job cleans up compiler child processes when the parent Client exits.

ART checks OAT versions, DEX checksums, boot dependencies, and class-loader context. Native loading preserves namespaces, code metadata, and executable-page adaptation. Missing metadata causes unadapted executable mappings to be rejected while allowing safe DEX fallback. OAT system scope does not expose APK-owned JNI namespaces.

Valid OAT can be loaded by later processes without the flag. The flag controls proactive preparation and cache reuse checks. Background wakeups do not inherit explicit command-line arguments; defaults are read from `runtime-features.properties` in the data root. See [runtime configuration](../usage.md#runtime-configuration-by-data-root) for the format.

## Coexistence with JIT

`--enable-aot --enable-jit` allows persistent OAT methods to execute as AOT while the image JIT publishes hot methods from uncompiled DEX. JIT code remains in the current process and is not automatically written back to OAT. ARM64 images enable Java JIT automatically, independently of native block caching. With the block executor, startup compilation lowers the default warmup/compilation thresholds from 1,000/10,000 to 100/1,000; explicit ART threshold options take precedence.

Preparation, compilation, and reuse do not require a Windows JDK/JVM, emulator, or ADB. Compilation can increase foreground waiting time.

## Experimental boot image preparation

`STONE_ART_BOOT_AOT=1` asks Client to generate an ART boot image before creating the VM. It uses the selected image's compiler and ISA, the complete prepared boot class path, the staged Stone runtime JAR and the image's `/system/etc/preloaded-classes` list. That list is required and determines which classes can be initialized into the image. Available module and system `etc/boot-image.prof` files are passed in boot-class-path order; at least one image profile is required. Compilation uses `speed`, a single image, LZ4 compression and a 512 MB Java compiler heap. This is an ART Java heap/code image, not Android's kernel `boot.img`; Stone still runs in a Windows process. Java JIT and `--enable-aot` remain separately available.

The first preparation blocks VM startup. Files are stored under `<data-dir>/data/dalvik-cache/stone-boot/<identity>.<process>.<tick>/<isa>/` as `boot.art`, `boot.oat` and `boot.vdex`. An exclusive lock prevents concurrent preparation of the same input identity. Identity includes the host compiler, image compiler and native dependencies, build properties, ordered boot JAR contents, preloaded classes, selected profiles, hardware/software rendering selection and compilation policy. Successful compilation rechecks the inputs and publishes a generation index only after all three artifacts and their digest exist. Failed generations retain their compiler log and cannot be reused through the index. Reuse checks the artifact contents and rejects reparse points in the generation and its files.

Client passes the selected boot image to ART and to subsequent APK AOT requests. APK cache identity also includes all three boot artifacts, preventing reuse across different boot dependencies. `[art-boot-aot]` distinguishes compilation and reuse; ART image diagnostics report loading or fallback. A completed compiler request alone does not establish boot-image loading or application compatibility. This option is experimental on both x86_64 images and translated ARM64 images.

On native x64, ART's private executable OAT mappings retain their original addresses while their GS TLS instructions are adapted for Windows. The adapter validates executable ELF segments and method ranges, including repeated symbol names, and excludes embedded literal data. Missing or unsupported metadata rejects the mapping. Full framework OAT metadata is read through a temporary read-only file view. Partial removal or replacement of adapted executable ranges and making them writable are unsupported. Acceptance requires actual mapped OAT adaptation, no imageless fallback, executable APK AOT acceptance and the application's own frame or behavior.

## Scope

APK compilation covers the actual application APK. Complex split-APK class-loader contexts, collection and merging of runtime profiles, incremental boot-image extensions, background maintenance and capacity reclamation are not implemented. The Windows ARM64 native ART backend is not implemented. Artifacts or successful compilation do not establish improved application performance.

See [AOSP ART configuration](https://source.android.com/docs/core/runtime/configure) for artifact and filter semantics.
