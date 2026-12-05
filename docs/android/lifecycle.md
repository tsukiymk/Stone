# Application lifecycle and Activity routing

Application, the main Looper, Activity, Service, and Binder objects in Client are managed by image ART. The window thread coordinates Win32 messages, input, and software drawing; Android components are not executed by StoneService.

## Foreground and background

Opening an APK creates its Application and launcher Activity. `--background` creates only the Application and required background components, without automatically opening the launcher page. Closing the window destroys Activities and releases drawing resources. The process remains alive while a Service, JobService, or supported wake request is active, then obtains Service confirmation before idle exit when no work remains.

Before application initialization, ART receives the selected APK's actual manifest target SDK. This preserves the image's SDK-dependent Java behavior instead of applying the VM's development-target defaults to every application.

Stone also installs the image's application compatibility callbacks before APK construction. It evaluates target-SDK thresholds and disabled defaults from prepared system and APEX compatibility XML files, then runs the image's pre-binding specialization hook. Unknown change IDs retain Android's enabled default. Missing or unreadable compatibility metadata fails startup explicitly. This includes the API 37 thread-pool change: older targets retain overridden `Thread.start()` dispatch, while target 37 uses the image's new behavior.

Local Service and broadcast requests can enqueue their real ActivityThread callbacks during `Application.attachBaseContext`. The main Looper dispatches those messages after application initialization; component ownership, package/user checks and unsupported process restrictions still apply.

Unordered local broadcasts apply required and excluded receiver permissions and excluded packages using the current application's actual grant policy. A denied permission suppresses delivery; it does not grant that permission. Ordered broadcasts and application-sent sticky broadcasts remain unsupported.

On API 37 images, `getHistoricalProcessStartReasons` supplies an isolated snapshot for the current package and user in this Client. It records actual bootstrap launch, application binding, `Application.onCreate` and successful window-presentation milestones. A new Client is a cold process start even when its compilation caches are warm. Records are not retained across Client exits; foreign package/user queries are denied, and device-wide history and completion listeners remain unsupported.

After Service grants idle retirement, or Client finishes its bounded Service shutdown, Client closes the Activity and drains Android queued writes before completing native process cleanup. Normal completion returns exit code 0; a reported cleanup failure returns 1. Client completion does not depend on unwinding an APK's main Looper or joining APK-owned non-daemon threads. The Service broker does not execute this Android cleanup.

Application execution locks constrain duplicate launches by data root and package identity. Persistent launch profiles bind code, data, image, and revocable identifiers. Service rechecks identity before restoring a background Client; old notifications, uninstalled packages, and revoked profiles cannot be used to launch another application.

## Pages, recreation, and input

`ActivityManager.getProcessesInErrorState()` returns null for a healthy Client. After the image reports a Java crash to the activity service, a caller with the application's UID can read a snapshot of that process's crash information until the Client exits. Frame-delay diagnostics do not register an Android ANR.

A Client retains an Activity back stack. Background pages and their popups are hidden and stop receiving input. Resources are released when a page is destroyed or the whole window closes.

Initial creation and recreation call the current ActivityThread Instrumentation's `callActivityOnCreate`, preserving application-installed creation hooks before page initialization. After starting the Activity and restoring any instance state, Stone calls `callActivityOnPostCreate` before resume. An Activity that finishes during creation or start skips subsequent callbacks. Both creation callbacks must call their superclass implementation; an Instrumentation hook does not bypass that requirement.

Stone identifies its built-in consent, settings, and document Activities by their exact class names. These screens use their own Application and plain image Instrumentation. APK Activities use the application's class loader, component factory, and installed Instrumentation hooks, including when a class shares a Java package with a built-in screen.

Application-requested recreation and host configuration changes use the image ActivityThread recreation path: save instance state and the original Intent, retain non-configuration instances and ViewModels, destroy the old page, and restore the new one. State is read with the APK ClassLoader. Failure cleanup does not destroy the same instance twice.

Back handling uses the image Activity's finish callback and preserves any result code and data. Ordinary launcher root pages follow Stone's minimize path; root pages invoked across Clients are not mistaken for launcher roots.

## Queries and cross-application launching

Running-task queries return an isolated snapshot of the current Client's single local task, including its actual base/top components, retained base Intent and Activity count. Limits, display selection and exclusion from visible recents are applied. Other Clients' tasks and Windows applications are not enumerated.

The image IntentFilter matches Activity/alias action, category, MIME, scheme, authority, path, and scheme-specific-part. Component enabled state, export status, permissions, and the default category are checked separately. Callers cannot alter cached manifest data by modifying returned objects.

Supported cross-Client Activity requests are authenticated by Service. Source and target use the same data root and image identity. Caller identity comes from trusted component and result relationships, not Intent extras. Routing uses process generations to prevent PID reuse, and Service replacement revokes temporary result relationships.

Cross-package payloads use a bounded value-only format supporting common strings, scalars, and byte[]. Arbitrary Parcelable/Serializable values from external APKs are not deserialized. Task flags, URI grants, ClipData, custom permissions, and nonstandard launch modes are limited by the supported routing scope.

This is not a complete Android task manager. Full cross-process task stacks, arbitrary process models, the system Resolver, App Links domain verification, and package visibility policies are not fully implemented.

## Local Services

Image ActivityThread handles supported local Service startup, binding, rebinding, stopping, and destruction. Foreground services associate notifications with ID ownership; Windows notification presentation is handled by [host integration](../windows/integration.md). Basic lifecycle support does not establish support for system-type permissions, service crash recovery, or long-term background behavior.

Binding a Service in a separate or isolated process returns `false` and logs the unsupported process. It does not create a local substitute, retain a connection, or deliver a callback. Starting such a Service remains explicitly unsupported.

Package-scoped implicit requests outside the current APK return no service (`false` for binding, `null` for startup), consistently with the local package query. They do not bind a host or OEM service. Local and unscoped implicit service dispatch remain explicitly unsupported.
