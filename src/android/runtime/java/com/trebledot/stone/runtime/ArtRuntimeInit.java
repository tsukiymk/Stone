package com.trebledot.stone.runtime;

/** Process initialization normally performed by Android's RuntimeInit. */
final class ArtRuntimeInit {
    private static boolean initialized;

    private ArtRuntimeInit() {}

    static synchronized void initialize(int targetSdk) throws ReflectiveOperationException {
        if (initialized) return;
        // A real application process receives its manifest SDK from Zygote.
        // JNI_CreateJavaVM otherwise leaves ART using its development target,
        // which enables newer restrictions even for older APKs.
        Class<?> vmType = Class.forName("dalvik.system.VMRuntime");
        Object vm = vmType.getMethod("getRuntime").invoke(null);
        vmType.getMethod("setTargetSdkVersion", int.class).invoke(vm, targetSdk);
        installCompatibility(targetSdk);
        // JNI_CreateJavaVM does not run RuntimeInit.commonInit. Use the image's
        // handlers so applications can wrap the Android crash handler, while
        // uncaught exceptions still get logged and terminate this Client.
        Class<?> loggingType = Class.forName("com.android.internal.os.RuntimeInit$LoggingHandler");
        java.lang.reflect.Constructor<?> loggingConstructor = loggingType.getDeclaredConstructor();
        loggingConstructor.setAccessible(true);
        Thread.UncaughtExceptionHandler logging = (Thread.UncaughtExceptionHandler) loggingConstructor.newInstance();
        Class<?> killType = Class.forName("com.android.internal.os.RuntimeInit$KillApplicationHandler");
        java.lang.reflect.Constructor<?> killConstructor = killType.getDeclaredConstructor(loggingType);
        killConstructor.setAccessible(true);
        Thread.UncaughtExceptionHandler handler = (Thread.UncaughtExceptionHandler) killConstructor.newInstance(logging);
        java.lang.reflect.Method preHandler = Class.forName("dalvik.system.RuntimeHooks")
            .getDeclaredMethod("setUncaughtExceptionPreHandler", Thread.UncaughtExceptionHandler.class);
        preHandler.setAccessible(true);
        preHandler.invoke(null, logging);
        Thread.setDefaultUncaughtExceptionHandler(handler);
        initialized = true;
    }
    private static void installCompatibility(int targetSdk) throws ReflectiveOperationException {
        // ActivityThread normally installs the system-server result before APK code runs.
        // Derive that result from the selected image, including libcore's ART APEX rules.
        java.util.TreeMap<Long, Boolean> changes = new java.util.TreeMap<>();
        java.util.ArrayList<java.io.File> directories = new java.util.ArrayList<>();
        directories.add(new java.io.File("/system/etc/compatconfig"));
        directories.add(new java.io.File("/system_ext/etc/compatconfig"));
        directories.add(new java.io.File("/system/system_ext/etc/compatconfig"));
        java.io.File[] modules = new java.io.File("/apex").listFiles();
        if (modules != null) {
            java.util.Arrays.sort(modules);
            for (java.io.File module : modules) if (module.isDirectory())
                directories.add(new java.io.File(module, "etc/compatconfig"));
        }
        int files = 0;
        int effectiveTarget = Math.min(targetSdk, android.os.Build.VERSION.SDK_INT);
        for (java.io.File directory : directories) {
            if (!directory.exists()) continue;
            java.io.File[] entries = directory.listFiles();
            if (entries == null) throw new IllegalStateException("Cannot read image compatibility rules: " + directory);
            java.util.Arrays.sort(entries);
            for (java.io.File file : entries) if (file.isFile() && file.getName().endsWith(".xml")) {
                try (java.io.InputStream input = new java.io.BufferedInputStream(new java.io.FileInputStream(file))) {
                    org.xmlpull.v1.XmlPullParser parser = android.util.Xml.newPullParser();
                    parser.setInput(input, null);
                    for (int event = parser.next(); event != org.xmlpull.v1.XmlPullParser.END_DOCUMENT; event = parser.next()) {
                        if (event != org.xmlpull.v1.XmlPullParser.START_TAG || !"compat-change".equals(parser.getName())) continue;
                        String id = parser.getAttributeValue(null, "id");
                        if (id == null) continue;
                        String since = parser.getAttributeValue(null, "enableSinceTargetSdk");
                        String after = parser.getAttributeValue(null, "enableAfterTargetSdk");
                        boolean disabled = Boolean.parseBoolean(parser.getAttributeValue(null, "disabled"));
                        if (since != null) disabled |= effectiveTarget < Integer.parseInt(since);
                        else if (after != null) disabled |= effectiveTarget <= Integer.parseInt(after);
                        changes.put(Long.parseLong(id), disabled);
                    }
                    files++;
                } catch (java.io.IOException | org.xmlpull.v1.XmlPullParserException | NumberFormatException error) {
                    throw new IllegalStateException("Cannot load image compatibility rules: " + file, error);
                }
            }
        }
        if (files == 0) throw new IllegalStateException("The image has no prepared application compatibility rules");
        long[] disabled = new long[(int) changes.values().stream().filter(Boolean::booleanValue).count()];
        int index = 0;
        for (java.util.Map.Entry<Long, Boolean> change : changes.entrySet())
            if (change.getValue()) disabled[index++] = change.getKey();
        Class.forName("android.app.AppCompatCallbacks").getMethod("install", long[].class, long[].class)
            .invoke(null, disabled, new long[0]);
        Class.forName("dalvik.system.AppSpecializationHooks").getMethod("handleCompatChangesBeforeBindingApplication")
            .invoke(null);
    }
}
