# Experimental ARM64 native bridge

`StoneClient --enable-native-bridge` permits ARM64 application libraries with an x86_64 Android image on Windows x64. ART, framework Java, Java JIT/AOT and image system libraries execute as x64. Application ARM64 instructions use Stone's ARM64 executor. This path requires no ARM64 system image or Windows JVM.

## Selection and compilation

Combine the option with an explicit application launch and a complete x86_64 system image:

```powershell
.\StoneClient.exe --apk C:\APKs\application-arm64.apk --system-image C:\Images\system-x86_64.img --data-dir C:\StoneData\bridge --enable-native-bridge --enable-aot --enable-jit
```

The option applies to that Client launch and is not saved in `runtime-features.properties`. It is rejected for package-management commands and non-x64 images. Service activations, secondary processes and later background wakeups do not inherit this explicit launch option.

If an APK contains x86_64 libraries, they remain preferred. An ARM64-only APK selects `lib/arm64-v8a/` when the bridge is enabled. Java-only applications remain native x64. The image's reported primary ABI stays x86_64; native ABI selection is handled separately. APK contents, ZIP entry digests, extracted-library checks, read-only publication and private-directory authorization remain in effect.

`--enable-aot` uses the x64 image compiler. APK OAT/VDEX reside under `<data-dir>/data/dalvik-cache/x86_64/`; optional [boot AOT](art-aot.md#experimental-boot-image-preparation) also uses x64. [Startup compilation](art-aot.md#startup-compilation) and Java JIT remain separately selectable. ARM64 native blocks have independent [executor and disk-cache options](arm64-translation-cache.md), including `STONE_ARM64_BLOCK_JIT=1`; enabling Java JIT alone does not enable that block compiler.

## Loading and JNI

Runtime and translated application libraries have separate namespaces and ISA policies. ARM64 dependencies resolve to APK-provided ARM64 libraries or typed NDK/HLE bindings. The loader never treats x64 image libraries as ARM64 dependencies. Private paths retain their full identity and Windows extended-path handling.

Program-header enumeration keeps ARM64 modules out of x64 unwinder callbacks and x64 modules out of ARM64 enumeration. Native system-image providers also resolve their imports in the x64 runtime context. The existing process-wide limit of 256 loaded Android ELF objects still applies across the image and application namespaces.

The selected ART must provide `NativeBridgeGetTrampoline2`, `NativeBridgeGetTrampolineForFunctionPointer` and `NativeBridgeIsNativeBridgeFunctionPointer`. Initialization rejects an image without these entry points. Static JNI lookup and dynamic `RegisterNatives` use ART's actual method shorty and calling type to create a SysV x64 to AAPCS64 adapter. Integer and floating-point register banks and stack spills are handled independently.

Translated JNI accesses the same x64 ART objects through checked guest handles and a Win64 proxy for the image's JNI tables. JNI calls return through the image ABI adapter; Java objects are not copied into a second VM. VM thread attachment and JNI exception state belong to that ART instance. Published adapters and their metadata remain alive through native TLS cleanup.

The Bitmap NDK bridge forwards `AndroidBitmap_getInfo`, `AndroidBitmap_lockPixels` and `AndroidBitmap_unlockPixels` to the selected x64 image. Successful locks retain the Bitmap and admit its actual pixel span to translated memory access until balanced unlock, including across JNI calls. Null parameters and unmatched unlocks return NDK errors. Pixel locks are bounded to 512 MiB each and 4096 simultaneous locks; hardware Bitmap pixel access and other Bitmap NDK exports are unsupported by this bridge.

WebView remains an x64 image provider with its own registered class loader. Applications that display WebView content need a complete eligible provider in the selected image; a placeholder APK cannot display that content. On supported `userdebug`/`eng` images, the existing process-local renderer policy also applies when application libraries use ARM64 translation. See [WebView selection and loading](art.md#webview-provider-selection-and-loading).

`[native-bridge]` reports bridge initialization and selection of an ARM64 application namespace. These messages establish configuration, not application compatibility. Acceptance requires actual translated native results, Java callbacks and exceptions, thread behavior, frame content and normal process exit.

## Limits

This option is experimental. Additional application class-loader namespaces, ARM32, other guest ISAs, cross-ISA C++ private objects, direct use of ARM64 libart internals, and arbitrary ARM64 generated-code ownership are unsupported. A missing dependency, unsupported import or invalid code owner fails explicitly. Public JNI/NDK adaptation does not supply a complete Android framework, service environment or sandbox. Verify each application and image separately.
