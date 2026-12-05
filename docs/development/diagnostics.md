# Logging and diagnostics

Diagnostics identify process and application state; they do not establish functional compatibility or performance. When reporting a problem, distinguish the host architecture, image API/ABI, executor, APK identity, actual arguments, and failure stage.

## Client logs

Process output uses `%LOCALAPPDATA%\Trebledot Productions\Stone\Logs` as its root, with a subdirectory named after the executable (without `.exe`):

- Client applications: `StoneClient/Applications/<packageName>-<timestamp>.log`.
- Client operations: `StoneClient/Operations/<operation>-<timestamp>.log`.
- User-session Service broker: `StoneService/<timestamp>.log`.
- Other processes using the process logger use their own executable name and `<timestamp>.log`.

The timestamp is local startup time in `yyyyMMdd-HHmmss-fffffff` format (seven fractional second digits). Filenames do not include process or thread IDs; records retain the process ID as `[p-<pid>]` for diagnostics. A filename collision selects a new timestamp without overwriting the existing file. Each process retains stdout and stderr in one file. Files are created only when a nonempty record is written, so silent runs leave no empty logs. Parent directories are created as needed without requiring a writable installation directory.

For `--package`, Client attaches the requested package name before application launch. For `--apk`, it initially logs as `Operations/launch-apk-...`, then moves that same file into `Applications` with the actual package name when Android resolves it, retaining all startup records. Failures before package resolution, including duplicate APK launches, retain the named operation log.

Package-management logs use operation names `package-list`, `package-install`, and `package-uninstall`. Other operation names are `startup` (before argument handling), `arguments` (argument validation), `help`, `isolated-worker`, and `launch-package` (before a valid package name can be attached). These names identify the command even when no application package is available. Existing logs from earlier layouts are retained in place and are not automatically migrated.

`STONE_LOG_DIRECTORY` can select an absolute log root for isolated diagnostic runs; executable subdirectories are still appended. CTest sets it under the Debug test tree. This override applies to both process logs and Android journals, independently of `--data-dir`. See [Windows packages](../windows/packaging.md) for installation layouts.

When troubleshooting, distinguish image preparation, ELF loading, VM initialization, application components, and window creation. A timeout or process exit does not mean the application became ready.

Missing libraries, unresolved imports, and unsupported ARM64 host calls are different errors. A library being present, a symbol resolving, or a VM being created does not establish correct API semantics or page content. See [native compatibility layers](../architecture/native-layers.md) for loading boundaries.

Unhandled native faults report the Windows module path and module-relative offset when the faulting address belongs to a Windows image. Diagnostic stack scanning also identifies executable Windows addresses among the first 128 stack words; these are address candidates, not an unwound call stack. Resolve offsets with symbols matching that exact executable or DLL; an offset alone does not identify the module or establish the cause of a fault.

Set `STONE_TRACE_MEDIA_PLAYER=1` to print Java exceptions from MediaPlayer HTTP source workers before they become media I/O errors. This includes transport, TLS and byte-range failures. The diagnostic does not change the media error callback or retry policy. Logs can contain source URLs and application headers; keep them private.

`STONE_TRACE_GL_DRAWS=1` records shader-program link results and the context/program before the first 64 calls to each observed core draw entry point, plus later draws with program zero. These queries do not consume GL errors, but they perturb timing. They identify calls and state rather than establish why a driver fault occurred.

Use `STONE_TRACE_GL_DRAWS=2` to log calls without adding GLES state queries. This mode records requested program IDs, not verified current state or link status. Both modes also report calls that toggle ANGLE validation.

## Windows service diagnostics

The installed SCM supervisor reports failures to the Windows Application event log with source `StoneService`. It does not create process text logs as LocalSystem. User-session brokers retain the ordinary process log behavior. Check `Get-Service StoneService` and the current user's `StoneService.exe --status` separately: a running SCM host does not prove that a session broker or an Android application is ready. Source-build `--serve` brokers do not require SCM registration.

## Android text logs

Client asynchronously submits accepted Android text logs to Service, isolated by actual package name and data root. Service stores complete lines with a size limit in `Logs/Android/<data-identity>/<package>.log` under the default Stone user directory and deletes the application's journal when it is uninstalled. The data identity is a hash of the normalized application data path, keeping journals from different `--data-dir` roots separate. Existing journals in the former `data/system/stone/logcat` directory are not moved automatically.

A restricted logcat dump is supported for the application's own UID. Exports use immutable paginated snapshots. A read interrupted by Service replacement fails explicitly rather than mixing old and new snapshots. Abrupt Client termination can lose unsubmitted batches. This is not device-wide logd and does not provide general shell/exec, access to other UIDs, continuous streaming, or arbitrary command arguments.

## Native heap statistics

The image's Debug JNI provides native heap size, allocated bytes and free bytes through the Windows CRT heap backend. These include native host allocations used by Stone; they are not an isolated APK allocation total or Java heap usage. Heap size records the largest footprint observed by heap snapshots, rather than an unsampled historical peak. Full Android PSS, RSS, smaps attribution and device-wide memory accounting are not established by these counters.

## Frames and thread information

`STONE_ART_DIAGNOSTICS=1` enables output under `data/stone-diagnostics/<package>/` in the application data root. `frame.png` contains the window frame; the hardware backend explicitly reads back the GPU target for this snapshot. `state.txt` contains the current Activity, configuration, resource/system/real-display metrics, and ordinary View state, including View and window focus. Visible child windows such as dialogs and popups are listed with their type, title and View tree, so an empty dialog container can be distinguished from failed text drawing. For Compose or WebView page contents, use the actual image as the reference. Capture protection applies to both pixels and diagnostic View state. With diagnostics enabled, translated JNI failures are also written to the Client log before the Java caller receives the link error, including failures subsequently caught by the application.

The full `1` mode also emits `[stone-native]` elapsed milliseconds for complete APK hashing, each archive-entry digest, cached-library verification, extraction and extracted-content verification. These phases distinguish hashing and decompression from subsequent ELF loading, APK AOT and Activity startup. A begin record without its completion record identifies an unfinished phase, not a successful preparation.

`STONE_ART_DIAGNOSTICS=frames` enables the same frame and View-state captures without Java thread watchdogs, automatic stack collection, or `threads.request` handling. Translated JNI failure tracing and native-library phase timings remain disabled in this mode. Capture protection remains enforced. Frame readback still perturbs execution; disable both diagnostic modes for formal timing.

In the same directory, `capture.request` requests the next frame and `threads.request` requests a Java thread snapshot. `FLAG_SECURE` masks protected content; diagnostics cannot bypass [capture protection](../android/graphics-input.md#capture-protection).

Before the first window exists, Application and launcher Activity initialization have separate watchdog lifetimes. If either phase lasts ten seconds, its watchdog writes `startup-threads.txt` with the phase name; `threads.request` requests another snapshot while that phase remains in progress. The watchdog stops when its phase completes or fails. Check the recorded uptime and file modification time because snapshots survive later launches.

If Activity creation fails, `activity-create-failure.txt` records its View types, resource IDs and visibility before failure cleanup, including hidden children. This structural dump omits control text and applies the same capture protection. Check its uptime and modification time when comparing launches.

On hardware window destruction, `[win32-gpu]` reports successful DXGI presents, swap-chain buffer resizes, CPU presentation calls, observed GLES pixel-read calls, and D3D11 staging readbacks. These counters cover the current process up to window destruction. To check the normal GPU presentation path, disable diagnostics and require `cpuPresents=0 glReadbacks=0 d3dReadbacks=0` alongside actual visible page content. Explicit diagnostic captures and pixel-checking probes intentionally increment readback counters. Zero CPU readbacks does not mean that GPU copies or synchronization have been eliminated.

When frames stop advancing for at least one second, the watchdog appends main-thread samples to `stalls.txt`, up to 120 samples per window loop. Its first sample also replaces `stalled-threads.txt` with a Java thread snapshot. While the main loop remains stalled, `threads.request` asks the watchdog to replace that snapshot again, including after the automatic sample limit. Collecting it does not depend on the stalled main loop servicing a request. Files can survive later launches; check their modification times and sample uptimes before attributing a stall to the current run.

The window watchdog remains active during window resource cleanup and stops in
its final cleanup handler. A stall in renderer destruction can therefore still
produce thread snapshots while the native window has already closed.

## APK input without desktop automation

The test-only `stone-art-probe --apk-interaction` mode runs the original APK through `ArtBoot`, including production code selection, native-library preparation and Activity lifecycle. It sends input to its own Windows window through the existing Android input queue. Desktop focus and mouse coordinates are not required. A functioning Windows graphics session is still required; this is not a headless renderer. Normal StoneClient does not expose this endpoint.

Build `stone-art-probe` and `stone-art-probe-dex` with `STONE_TESTS=ON`. Use the prepared image and isolation rules in the [component tests and fixtures instructions](build.md#component-tests-and-fixtures). For example, with all paths under `bin/x64/ReleaseTest/` and an isolated `STONE_ART_DATA_DIRECTORY`:

```powershell
& "$testBin/subsystem/Release/stone-art-probe.exe" `
    $prepared "$testBin/fixtures/art-probe/classes.dex" `
    $apk --apk-interaction "$testRuntime/stone-art-runtime.jar"
```

Set `STONE_ART_PROBE_JIT=1` for ART JIT and `STONE_ART_PROBE_NATIVE_BRIDGE=1` for a foreign-ABI APK. Keep runtime dependencies beside the isolated test executable. Use `STONE_ART_DIAGNOSTICS=frames` to inspect fresh page pixels and state. Input polling checks a ten-minute deadline on the Android main Looper; use an outer process timeout to bound startup or a stalled Looper. The probe fails if the window closes without a test close request.

The probe writes `stone-test/input-ready.json` under its selected data directory once the window exists. The metadata identifies the session, PID, current viewport and capture protection. The sender validates that the endpoint and receiver executable are under the selected configuration's x64 test tree and rejects reparse-point endpoints:

```powershell
$endpoint = "$testData/stone-test"
pwsh -File test/windows/integration/art/SendApkInput.ps1 `
    -Endpoint $endpoint -Configuration Release -Action tap -X 100 -Y 120 -Width 360 -Height 640
pwsh -File test/windows/integration/art/SendApkInput.ps1 `
    -Endpoint $endpoint -Configuration Release -Action text -Text 'test query'
pwsh -File test/windows/integration/art/SendApkInput.ps1 `
    -Endpoint $endpoint -Configuration Release -Action key -Key 27
pwsh -File test/windows/integration/art/SendApkInput.ps1 `
    -Endpoint $endpoint -Configuration Release -Action checkpoint `
    -Activity 'your.package.SearchActivity' -Text 'test query'
pwsh -File test/windows/integration/art/SendApkInput.ps1 `
    -Endpoint $endpoint -Configuration Release -Action close
```

Read the actual viewport and fresh diagnostic frame before choosing tap coordinates. Version 1 requests require the current random session and a positive increasing ID. The receiver rejects replayed IDs, stale viewport dimensions, malformed UTF-8, requests over 4096 bytes, text over 256 UTF-16 code units, invalid surrogates and control characters. Supported keys are Backspace, Enter, Escape (Android Back), and the four arrow keys. Requests and replies use atomic file replacement; the sender serializes writers and never replaces an outstanding request. A timeout leaves the action outcome unknown: inspect the reply and application state before sending another action. Protected or unavailable windows reject input except close.

A `queued` response proves only that test input was submitted. Confirm its effect using a newer frame or Android callback, and verify normal process exit separately. `checkpoint` checks the runtime's actual current Activity and laid-out decor. An optional `-Text` requires an exact text match in a visible, nonempty TextView, with traversal bounded to 8192 Views. It returns `verified` or `pending` and is subject to the same capture-protection checks. `-Rendered` additionally waits for two natural renderer visits with distinct drawing timestamps after the matching state and latest test input. It never forces invalidation or drawing. The reply includes the observed visit count. These checks do not inspect Compose/WebView contents or prove that pixels were presented; retain separate visual acceptance.

`-Action diagnostic` writes `failure-state.json` beside the endpoint, with the current Activity and at most 8192 visible Views, including bounds, text, alpha and background type/opacity. Individual strings are limited to 256 characters. It does not capture pixels or child-window surfaces. Both native capture protection and the runtime's secure-window state are checked before publication. This action is intended for failed runs after their timing has been rejected; do not invoke it inside formal measurement intervals.

Reply publication retries atomic replacement at most ten times with 20 ms between attempts. Existing complete replies remain available during transient Windows sharing conflicts; persistent failure closes the probe and fails the test. These diagnostics and file polling perturb execution. When comparing configurations through this explicit test host, keep its executable, polling, workload, viewport and validation policy identical; disable screenshots, stack collection and execution profiling, and report the test-host overhead separately from production Client measurements.

## Performance and experimental options

`STONE_TRACE_VIDEO_TIMINGS=1` reports CPU-produced YV12 output in two-second windows, grouped by dimensions. Each `[art-video]` record contains the submitted frame count, observation interval, average color-conversion and upload times, maximum combined time, and maximum interval between completed uploads. Observation windows retain the wait after the previous window's final upload. Counts describe completed CPU uploads into the image buffer queue. They do not establish DXGI presentation rate or attribute the wait before unlocking to a decoder, network or buffer consumer. Streams with matching dimensions share these diagnostic counters. Keep this option disabled for ordinary execution and formal timing outside this diagnostic.

Screenshots, thread stack collection, per-method logging, and native execution statistics perturb execution. For comparisons, fix the executable, image, APK, application data, window size, cache state, and actual compiler options. Keep troubleshooting diagnostics separate from formal timing runs.

The ART launch integration driver records cumulative host-process CPU time and
peak working set when it observes the first-frame marker (`firstFrameCpuMs` and
`firstFramePeakWorkingSetBytes` in `launch-timing.json`). These include ART and
other process threads; they do not isolate translated CPU work or establish that
application content is ready.

The same timing file records `observationCpuMs` and `observationWallMs` for the
driver's observation interval after readiness. CPU time covers all Client threads;
compare equal observation durations and application behavior. Neither value
establishes that a video played continuously or that input was handled correctly.

Timing JSON is published by replacing a complete snapshot. A live monitor should
open it with read, write and delete sharing so publication is not blocked by the
reader. A retained timing file does not establish that its process is still live.

The driver uses hidden startup window state by default. For interactive checks,
`-ClientWindowStyle Normal` requests normal startup window state and records that
choice in the timing file. Verify the actual application page and input separately.

`test/windows/integration/art/RunLaunch.ps1` waits ten seconds for Client
retirement by default. For shutdown diagnostics, `-RetirementTimeoutSeconds`
selects a bounded wait of one to 120 seconds and records the chosen limit in the
timing file. A longer wait does not waive normal-exit or forced-termination checks.

`STONE_ARM64_PROFILE=1` also reports the sixteen images with the most retained interpreter instruction samples. These totals include all retained hotspot PCs, rather than only the sixteen printed individual hotspots. They exclude native-block execution, samples dropped at the hotspot limit and unpublished thread-local tails. They identify interpreted instruction activity, not CPU-time proportions or video frame rate.

Image preparation, VM initialization, page content, input response, and per-frame drawing are different metrics. JIT publication, cache hits, fewer block dispatches, or sample counts do not directly establish application speedups or CPU-time proportions. See [ART](../runtime/art.md) and [translation caching](../runtime/arm64-translation-cache.md) for experimental configuration.
