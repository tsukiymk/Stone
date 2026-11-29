package com.trebledot.stone.runtime;

import android.os.Process;
import java.lang.reflect.Method;

/** Actual milestones for this Client's current Android process, not a device-wide history. */
final class ArtProcessStart {
    private static ArtProcessStart current;
    private final ArtPackage apk;
    private final long launch;
    private final boolean foreground;
    private long bind, onCreate, firstFrame;
    private boolean failed;

    private ArtProcessStart(ArtPackage apk, long launch, boolean foreground) {
        this.apk = apk; this.launch = launch; this.foreground = foreground;
    }
    static synchronized void begin(ArtPackage apk, long launch, boolean foreground) {
        if (current != null) throw new IllegalStateException("Process start has already been recorded");
        current = new ArtProcessStart(apk, launch, foreground);
    }
    static synchronized void binding(ArtPackage apk) {
        if (current == null) current = new ArtProcessStart(apk, System.nanoTime(), false);
        if (current.apk != apk) throw new IllegalStateException("Process start package mismatch");
        current.bind = System.nanoTime();
    }
    static synchronized void onCreate() { if (current != null) current.onCreate = System.nanoTime(); }
    static synchronized void firstFrame() {
        if (current != null && current.firstFrame == 0) current.firstFrame = System.nanoTime();
    }
    static synchronized void failed() { if (current != null) current.failed = true; }

    static synchronized Object query(Object[] args) throws ReflectiveOperationException {
        if (current == null) throw new IllegalStateException("Process start is not initialized");
        ArtProcessStart start = current;
        if ((Integer) args[2] != start.apk.applicationInfo.uid / 100000
                || (args[0] != null && !start.apk.applicationInfo.packageName.equals(args[0])))
            throw new SecurityException("Process start queries are limited to the current package and user");
        if ((Integer) args[1] < 0) throw new IllegalArgumentException("Negative process start record limit");
        Class<?> type = Class.forName("android.app.ApplicationStartInfo");
        Object info;
        try { info = type.getConstructor(long.class).newInstance(start.launch / 1_000_000); }
        catch (NoSuchMethodException olderImage) { info = type.getConstructor().newInstance(); }
        set(type, info, "setPid", Process.myPid());
        set(type, info, "setRealUid", start.apk.applicationInfo.uid);
        set(type, info, "setPackageUid", start.apk.applicationInfo.uid);
        set(type, info, "setDefiningUid", start.apk.applicationInfo.uid);
        type.getMethod("setProcessName", String.class).invoke(info, ArtProcess.current(start.apk));
        type.getMethod("setPackageName", String.class).invoke(info, start.apk.applicationInfo.packageName);
        set(type, info, "setReason", type.getField(start.foreground ? "START_REASON_LAUNCHER" : "START_REASON_OTHER").getInt(null));
        set(type, info, "setStartType", type.getField("START_TYPE_COLD").getInt(null));
        set(type, info, "setStartupState", type.getField(start.failed ? "STARTUP_STATE_ERROR"
            : start.firstFrame != 0 ? "STARTUP_STATE_FIRST_FRAME_DRAWN" : "STARTUP_STATE_STARTED").getInt(null));
        Method timestamp = type.getMethod("addStartupTimestamp", int.class, long.class);
        for (Object[] milestone : new Object[][] {
                {"START_TIMESTAMP_LAUNCH", start.launch}, {"START_TIMESTAMP_BIND_APPLICATION", start.bind},
                {"START_TIMESTAMP_APPLICATION_ONCREATE", start.onCreate}, {"START_TIMESTAMP_FIRST_FRAME", start.firstFrame}}) {
            if ((Long) milestone[1] != 0) timestamp.invoke(info, type.getField((String) milestone[0]).getInt(null), milestone[1]);
        }
        if (start.foreground) type.getMethod("setIntent", android.content.Intent.class).invoke(info, start.apk.launchIntent());
        return info;
    }
    private static void set(Class<?> type, Object info, String name, int value) throws ReflectiveOperationException {
        type.getMethod(name, int.class).invoke(info, value);
    }
}
