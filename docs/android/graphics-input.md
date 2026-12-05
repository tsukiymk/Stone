# Graphics, windows, input, and configuration

Stone drives image ViewRoot, Canvas, and the current Activity inside its own Win32 window. Native x64 API 37 images use HWUI hardware rendering by default. Fonts, resources, and libhwui come from the selected image. Client manages host windows and input events.

## Software drawing and bitmaps

`STONE_ART_SOFTWARE_RENDERING=1` explicitly selects software window drawing, including on native x64 API 37 images. It must be set before Client starts; experimental boot-image preparation binds this selection into the boot cache identity and passes it to the compiler VM. Unset or other values preserve automatic renderer selection. This switch is useful for images whose HWUI command-buffer backend is unsupported; it does not validate their hardware path.

An Activity root can cache a software frame until invalidated. Layout, animation, View invalidation, and explicit redraws trigger new drawing. Draw observers still run each frame, and invalidations during drawing are not lost. Failed frames are not cached as valid. Resizing and destruction release old bitmaps and Canvas objects; child windows are composited independently.

Software Activity roots are registered with the image's WindowManagerGlobal for layout-parameter updates and window-view queries, and removed on detach. They remain surface-free; registration does not enable SurfaceFlinger traversal. Default-display window contexts retain their tokens and receive configuration changes.

The x64 host owns the image's empty SurfaceControl transactions used by these roots. Commit listeners run once after apply through their requested Java executors; merging moves listeners, while clearing or closing discards them and releases their references. This includes sensitive-view cleanup during Activity destruction without starting native Binder. Up to 4096 transactions and 4096 pending listeners are retained. SurfaceControl compositor-layer creation and transaction parcel transport report unsupported errors; these callbacks do not establish SurfaceFlinger presentation or Android screen-projection support.

Software windows convert ImageDecoder default/hardware allocator requests and BitmapFactory HARDWARE preferences to software storage while keeping image decoding in the image implementation. BitmapFactory uses a separate Options copy and writes back output fields without temporarily modifying caller inputs.

Picture recording, copying and Canvas playback use the selected image's native graphics implementation, including the recorded dimensions and drawing commands.

New bitmap defaults follow the window's current display density, including Windows DPI changes. This keeps cached text images at their measured pixel size when drawn on the software Canvas, while bitmaps with an explicit resource density retain Android's normal density scaling.

BitmapRegionDecoder uses the image's native decoder for cropped image regions. Native x64 ART also registers the image EGL14 JNI alongside the existing EGL and GLES bindings; software window and hardware Surface limitations still apply.

Stone's NativeWindow, image queues, and HardwareBuffer cannot be mixed with image-native handles. Hardware Surface conversions, drivers, and GPU paths have separate limits. Working software pixels do not establish support for the complete Android graphics stack.

Java ImageReader and SurfaceImage use the selected image's complete JNI provider in libandroid_runtime, including Builder construction, image acquisition, SyncFence, and cleanup. Their producer Surfaces and buffers remain image-owned; they cannot be converted into Stone software queues. Images outside the hardware adapter's API/ABI scope retain explicit UnsupportedOperationException errors for HWUI HardwareRenderer creation, including Surface.lockHardwareCanvas. Registration and an empty reader's lifecycle do not establish GPU allocation support.

Flutter embedding v2 Activities follow the selected window renderer, with Impeller disabled. Native x64 API 37 images use Flutter's OpenGL renderer and compose embedded Android Views, including WebView, through HWUI. Images without the hardware adapter use Flutter's software renderer and Stone's CPU Surface queue. WebView also needs a working renderer process mode, described under [ART WebView loading](../runtime/art.md#webview-provider-selection-and-loading).

Public NativeWindow and HardwareBuffer entry points obtained by `dlopen`/`dlsym` from `libnativewindow.so` share the Windows implementations used by `libandroid.so`. CPU buffer allocation retains the same handle ownership across both libraries. Image libgui/HWUI retain their image-owned NativeWindow dependency for private GraphicBuffer objects. GPU usage and Java hardware conversions require the hardware backend below; otherwise they retain explicit unsupported errors.

## HWUI hardware rendering

The selected image's immutable API and ABI properties select the hardware backend automatically for native x64 API 37 ART. No environment opt-in is required. Impeller remains disabled. Other image APIs and translated ARM64 retain the software backend because they do not have this gralloc adapter. A physical D3D11 device is required; WARP allocation is rejected, and hardware initialization failures are reported rather than silently falling back to software. Startup logs identify the selected window renderer.

The image's Skia OpenGL HWUI renderer records and draws the actual Android Canvas commands. Its offscreen clock avoids SurfaceFlinger display events. Image GraphicBuffer, HardwareBuffer, ImageReader, and BufferQueue objects retain their Android ABI and ownership; Windows supplies their D3D11 texture storage. Local BufferQueue identity queries use the actual Client PID and application UID, without starting a native Binder driver. No remote native Binder transport is provided.

Native x64 command rings can map one memory file into adjacent aliases within Stone-owned anonymous reservations. Writes remain coherent across the wrap boundary, and a complete ring unmap releases both views. Fixed shared mappings cannot replace arbitrary Windows allocations; partial shared-view release remains unsupported.

RGBA_8888 and IMPLEMENTATION_DEFINED single-layer GPU render/sample targets are supported. Opaque targets use RGBA GPU storage. EGL window frames are copied on the GPU into dequeued image buffers and completed synchronously before queueing. EGL native-buffer imports retain the same D3D11 storage for texture consumers. CPU reads of explicitly readable RGBA buffers use staging storage.

`STONE_ART_TEXTURE_VIEWS=1` opts native x64 API 37 windows into an image ThreadedRenderer attached to the ViewRoot. This enables the image's TextureView, TextureLayer and SurfaceTexture implementations, including actual surface-available, frame-update and detach callbacks. Set it before Client starts and keep hardware rendering enabled. The root records into a RenderNode and submits to its image-owned ImageReader; resizing replaces the target while retaining the renderer and its texture layers. Unset or other values retain the existing window and software SurfaceTexture paths.

With that option enabled, explicitly CPU-writable RGBA GPU buffers accept CPU producers. Locks retain staging pixels, including pixels outside the modified rectangle; unlock uploads to the same D3D11 texture consumed by EGLImage and HWUI. Concurrent readers share the staging view, and a writer has exclusive access. Public NativeWindow format, geometry, lock and post calls on image-owned windows use the selected image's implementations. MediaPlayer and video MediaCodec can therefore submit decoded RGBA pixels to TextureView; this uses CPU conversion and upload. A Canvas producer and a media producer must use separate producer connections, following Android's Surface ownership rules.

CPU producers can also request even-sized YV12 sampled textures with the TextureView option. SurfaceView requests sampling usage on its consumer and lets its application producer declare CPU-write or GPU-render usage. The mapper exposes persistent Y, Cr and Cb planes through ordinary locks and YCbCr locks. Each plane has its own 16-byte-aligned row stride. Unlock converts the visible pixels to RGBA and uploads them to the EGLImage texture. The converter handles SDR BT.601 and BT.709 with full or limited range. Unspecified dataspace uses limited range and selects BT.709 at heights of 720 or more. See the [Android YV12 layout](https://developer.android.com/reference/android/graphics/ImageFormat#YV12).

The hardware window root draws into an image-owned ImageReader target. SurfaceView producer buffers are imported as hardware Bitmaps and composed by HWUI; a GPU layer isolates SurfaceView hole clearing from the producer content. Client submits the completed root texture to a DXGI flip-discard swap chain on the HWND thread, using the same ANGLE D3D11 device. Normal presentation performs GPU copies without reading pixels into CPU memory. Size changes replace the root target and resize the swap-chain buffers; input coordinates follow the source dimensions. FLAG_SECURE applies Windows capture protection before presenting protected frames.

Explicit diagnostic snapshots still read back the requested frame. Keep `STONE_ART_DIAGNOSTICS=0` when checking presentation without CPU readback. See [graphics diagnostics](../development/diagnostics.md#frames-and-thread-information) for the window counters.

Protected content, CPU writes without the TextureView option, other YUV formats, multiple layers, raw allocation handles, extra allocator options, external sync_file fences, and cross-process graphics sharing remain unsupported. Hardware rendering does not provide a complete Android compositor or graphics sandbox. The TextureView option does not establish compatibility with every application's native player, network stream or DRM implementation.

A direct `libandroid.so` dependency binds public NativeWindow and HardwareBuffer operations to that same host bridge, ahead of image exports reached through other dependencies such as `libjnigraphics.so`. This keeps acquisition and release consistent with Java software Surface conversion. Image consumers without that direct public dependency retain their image-owned implementations.

Software Surface requests for a nonzero frame rate return an unsupported status; they do not change the Windows display refresh rate. Clearing a rate succeeds because no refresh-rate vote is retained. Invalid rates and public compatibility/strategy values retain Android argument errors. Image-owned Surfaces keep the image's frame-rate implementation, while Stone handles never enter it.

The Windows-backed video MediaCodecs can publish decoded pixels into a Stone software Surface queue. SurfaceView uses the software composition path. SurfaceTexture streams upload RGBA buffers to a real ANGLE external-OES texture, preserving frame timestamps and image Handler notifications; EGL14 can render back into a software Surface. Single-buffer SurfaceTexture mode is unsupported. See [audio and media](audio.md#video-mediacodec) for decoder formats and output modes.

Guest EGL first probes the Windows D3D11 ANGLE backend, then Vulkan and OpenGL, and finally D3D11 WARP. A display handle is selected only after initialization succeeds. Available backends depend on the ANGLE build and host drivers.

The Windows ANGLE build serializes shared context calls and checks the active context on each GLES call. This restores D3D11 framebuffer and other cached state when separate threads use different contexts on the same display.

The bundled ANGLE build includes D3D11 and WARP. Stone loads `libEGL.dll` and `libGLESv2.dll` only from the executable's directory, independently of the working directory, including package-management and Service-created Clients. Missing or incompatible EGL/GLES DLLs cause graphics initialization to fail. ANGLE loads D3DCompiler through the Windows DLL search rules; this dependency is bundled as `d3dcompiler_47.dll`. See [ANGLE sources and licenses](../third-party/angle.md).

Chromium's ANGLE and robustness entry points use checked Khronos prototypes, including mixed floating-point arguments and stack arguments. EGL procedure lookup also resolves ANGLE's procedure-only exports. GLES extension enumeration hides `GL_KHR_debug` and `GL_ANGLE_blob_cache`, whose driver callbacks do not yet have a guest ABI bridge; string, indexed, and count queries agree.

## ARM64 Vulkan software Surfaces

The ARM64 Vulkan command adapter can present into a Stone software screen Surface. Each Surface retains its NativeWindow and owns an unshown Win32 Vulkan target with an independent message pump. The real Windows Vulkan driver supplies the swapchain images, acquisition, presentation and synchronization. Before presentation, private transfer commands copy the selected image into mapped host memory; after successful presentation, its RGBA pixels enter the Android software queue and follow the existing SurfaceView composition path. This preserves Android overlays instead of replacing the Activity root with a direct Vulkan window.

This path requires a graphics-capable present queue, transfer-source support and opaque composition on the native swapchain. It supports single-layer RGBA8/BGRA8 UNORM or sRGB images with the sRGB nonlinear color space and identity transform. Opaque presentation ignores source alpha, including a zero alpha channel; the software queue receives opaque pixels with the same RGB values. Queue dimensions must match the swapchain extent. Each swapchain image has a separate present semaphore; private buffers, command pools and synchronization objects do not enter guest handle tables. Resizing updates surface capabilities and requires the usual swapchain replacement. Image-owned HWUI NativeWindows, image-reader/encoder queues, transparent swapchains, HDR, protected images and combined presentation of multiple software swapchains remain unsupported.

Pixel transfer currently waits for GPU completion and copies through CPU memory on every frame. Readback prefers host-cached memory, with explicit invalidation when that memory is not coherent, rather than reading a write-combined upload heap. It is a compatibility path, not zero-copy Vulkan composition or evidence of game performance. `STONE_TRACE_DEVICEINFO=1` reports the first software Vulkan frame, the first frame with nonblack RGB pixels, and each 120th frame, including extent, source alpha, elapsed time and the selected memory's cache flag. Disable this diagnostic scanning for formal performance comparisons. `stone-core-vulkan` requires a working Windows Vulkan driver and checks real GPU colors, opaque composition with zero source alpha, channel conversion, repeated image reuse, resize, cancellation and swapchain retirement through the command adapter. It does not execute a complete Android Vulkan application.

## Window resizing

The launcher Activity's resizeableActivity takes precedence over the application declaration; aliases use their target's policy. Default policy follows the target SDK and image resizeMode. Resizable windows provide borders and a maximize button; non-resizable windows keep a fixed size.

After a resize drag ends, maximization, or restoration, Stone updates display information, pixel/dp dimensions, orientation, layout, and window bounds, then dispatches image configuration callbacks or recreates the Activity. Minimization does not publish zero dimensions, and a scaled placeholder may remain visible during dragging. Android split-screen and picture-in-picture are not provided.

Resource metrics retain both current and original display dimensions and density. Image compatibility processing during a configuration-only resource update therefore preserves the window's metrics instead of restoring uninitialized values.

The visible Activity's fixed portrait/landscape requests also swap the window dimensions through this same configuration path. Releasing a fixed-axis request restores the previous user axis. A maximized window keeps the monitor's geometry; sensor-driven physical device rotation is unavailable.

## Text, keyboard, and mouse

The virtual keyboard uses image `Virtual.kcm` and keylayout files. The image handles case, symbols, modifiers, and shortcut matching. Consecutive Win32 text events can reuse the current input connection, but commit characters individually and recheck the target. Focus changes or event boundaries close the connection.

Left-button presses and drags emulate a single finger with SOURCE_TOUCHSCREEN and TOOL_TYPE_FINGER, including release and capture cancellation. Right-button gestures and wheel events retain mouse semantics. Focus notifies both View and ViewTreeObserver; the image editor draws cursors and editing menus. Removing a child window dispatches detach and releases its input resources.

Software roots also notify the image ImeFocusController before and after window focus changes and when the window is dismissed. This lets WebView editors establish their image input connections. The local input-method service returns the image's NO_IME result, including the matching sequence callback on images with asynchronous input startup; it does not advertise an Android keyboard engine.

The Windows Looper dispatches all ready native descriptor callbacks before returning to Java, including when a queue wake is ready at the same time. Socket read, write, error, and hangup readiness uses the NDK Looper event flags alongside event counters and timers. Ready descriptors without callbacks retain their individual identifiers across polls. A callback that replaces its own descriptor registration does not remove the replacement when it returns zero.

Committed UTF-16 text is distinct from the complete IME composition process. Windows IME pre-edit text, candidate windows, multitouch, and full keyboard layout/device capabilities remain limited.

## Language and theme

ART initialization reads Windows preferred languages and application light/dark settings and publishes them to LocaleList, the default Locale, and Resources. Host changes are observed in the background. Application language and night-mode overrides are persisted per application; clearing an override resumes following the host.

ACTION_APP_LOCALE_SETTINGS uses the current package URI, with languages from the APK localeConfig. Cancellation saves nothing. Confirmation updates resources through LocaleManager and follows normal Activity recreation. Automatic night mode uses the Windows application theme rather than calculating sunrise and sunset.

## Capture protection

When the current Activity or a visible child window sets FLAG_SECURE, Client applies Windows capture protection to the top-level HWND. Background or hidden pages do not affect the current page. Diagnostic PNG/state output masks protected content as well, without replacing normally displayed content.

Capture policy depends on Windows session and window capabilities. Software drawing, actual host capture, and hardware graphics are separate boundaries; support for one does not establish compatibility for the others.
