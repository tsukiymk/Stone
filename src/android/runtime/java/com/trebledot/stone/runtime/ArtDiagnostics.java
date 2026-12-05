package com.trebledot.stone.runtime;

import android.app.Activity;
import android.graphics.Bitmap;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;

/** Opt-in developer snapshots; GPU readback occurs only when a snapshot is requested. */
final class ArtDiagnostics {
    private static final boolean ENABLED = Boolean.getBoolean("stone.diagnostics");
    private static final boolean THREADS = !"false".equals(System.getProperty("stone.diagnostics.threads"));
    private boolean captured;
    private boolean lastSecure;
    private long nextCheck;
    private final File directory;
    private volatile long lastFrame;
    private volatile boolean stopped;
    private Thread watchdog;

    ArtDiagnostics(Activity activity) {
        directory = new File("/data/stone-diagnostics", ArtProcess.diagnosticName(activity.getPackageName()));
    }

    static Thread watchStartup(String packageName, String phase) {
        if (!ENABLED || !THREADS) return null;
        File directory = new File("/data/stone-diagnostics", ArtProcess.diagnosticName(packageName));
        Thread watcher = new Thread(() -> {
            boolean captured = false;
            long began = android.os.SystemClock.uptimeMillis();
            for (;;) {
                try { Thread.sleep(1000); }
                catch (InterruptedException done) { return; }
                File request = new File(directory,"threads.request");
                if (!request.isFile() && (captured || android.os.SystemClock.uptimeMillis()-began < 10000)) continue;
                try {
                    if (!directory.isDirectory() && !directory.mkdirs()) continue;
                    try (Writer output = new OutputStreamWriter(new FileOutputStream(new File(directory,"startup-threads.txt")), StandardCharsets.UTF_8)) {
                        output.write("uptime="+android.os.SystemClock.uptimeMillis()+" phase="+phase+"\n");
                        for (java.util.Map.Entry<Thread, StackTraceElement[]> entry : Thread.getAllStackTraces().entrySet()) {
                            output.write("\n"+entry.getKey().getName()+" "+entry.getKey().getState()+"\n");
                            for (StackTraceElement frame : entry.getValue()) output.write("  "+frame+"\n");
                        }
                    }
                    captured = true;
                    if (request.isFile() && !request.delete()) Log.w("StoneDiagnostics","Could not clear startup thread request");
                } catch (Exception error) { Log.w("StoneDiagnostics","Startup thread snapshot failed",error); }
            }
        },"Stone startup watchdog");
        watcher.setDaemon(true); watcher.start();
        return watcher;
    }

    void start() {
        if (!ENABLED || !THREADS || watchdog != null) return;
        lastFrame = android.os.SystemClock.uptimeMillis();
        Thread main = Thread.currentThread();
        watchdog = new Thread(() -> {
            int samples = 0;
            while (!stopped) {
                try { Thread.sleep(1000); }
                catch (InterruptedException done) { return; }
                long delay = android.os.SystemClock.uptimeMillis() - lastFrame;
                File request = new File(directory, "threads.request");
                boolean requested = delay >= 1000 && request.isFile();
                if (stopped || delay < 1000 || samples >= 120 && !requested) continue;
                try {
                    if (!directory.isDirectory() && !directory.mkdirs()) continue;
                    if (samples < 120) {
                        try (Writer output = new OutputStreamWriter(new FileOutputStream(new File(directory, "stalls.txt"), true), StandardCharsets.UTF_8)) {
                            output.write("\nuptime=" + android.os.SystemClock.uptimeMillis() + " frameDelayMs=" + delay + "\n");
                            for (StackTraceElement frame : main.getStackTrace()) output.write("  " + frame + "\n");
                        }
                    }
                    if (samples == 0 || requested) {
                        try (Writer output = new OutputStreamWriter(new FileOutputStream(new File(directory, "stalled-threads.txt")), StandardCharsets.UTF_8)) {
                            for (java.util.Map.Entry<Thread, StackTraceElement[]> entry : Thread.getAllStackTraces().entrySet()) {
                                output.write("\n" + entry.getKey().getName() + " " + entry.getKey().getState() + "\n");
                                for (StackTraceElement frame : entry.getValue()) output.write("  " + frame + "\n");
                            }
                        }
                        if (requested && !request.delete()) Log.w("StoneDiagnostics", "Could not clear stalled thread dump request");
                    }
                    samples++;
                } catch (java.io.IOException | RuntimeException error) {
                    Log.w("StoneDiagnostics", "Could not sample software frame stall", error);
                    return;
                }
            }
        }, "Stone frame watchdog");
        watchdog.setDaemon(true);
        watchdog.start();
    }

    void close() {
        stopped = true;
        if (watchdog != null) watchdog.interrupt();
    }

    static void creationFailure(Activity activity, Throwable failure) {
        if (!ENABLED) return;
        try {
            File directory = new File("/data/stone-diagnostics", ArtProcess.diagnosticName(activity.getPackageName()));
            if (!directory.isDirectory() && !directory.mkdirs()) return;
            try (Writer output = new OutputStreamWriter(new FileOutputStream(new File(directory, "activity-create-failure.txt")), StandardCharsets.UTF_8)) {
                boolean secure = (activity.getWindow().getAttributes().flags & android.view.WindowManager.LayoutParams.FLAG_SECURE) != 0
                    || ArtServices.windows.captureSecure(activity);
                if (secure) { output.write("capture=redacted\nreason=FLAG_SECURE\n"); return; }
                output.write("uptime=" + android.os.SystemClock.uptimeMillis() + "\nactivity=" + activity.getClass().getName()
                    + "\nfailure=" + failure.getClass().getName() + "\nconfiguration=" + activity.getResources().getConfiguration()
                    + "\nresourceMetrics=" + activity.getResources().getDisplayMetrics() + "\n");
                dumpStructure(activity.getWindow().getDecorView(), output, 0);
            }
        } catch (java.io.IOException | RuntimeException error) {
            Log.w("StoneDiagnostics", "Could not capture failed Activity structure", error);
        }
    }

    private static void dumpStructure(View view, Writer output, int depth) throws java.io.IOException {
        if (depth > 64) return;
        String resource = "";
        if (view.getId() != View.NO_ID) {
            try { resource = view.getResources().getResourceName(view.getId()); }
            catch (android.content.res.Resources.NotFoundException absent) { resource = "unknown"; }
        }
        output.write(depth + " " + view.getClass().getName() + " id=" + view.getId() + " resource=" + resource
            + " visibility=" + view.getVisibility() + " children=" + (view instanceof ViewGroup ? ((ViewGroup)view).getChildCount() : 0) + "\n");
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup)view;
            for (int index = 0; index < group.getChildCount(); index++) dumpStructure(group.getChildAt(index), output, depth + 1);
        }
    }

    void capture(Activity activity, Bitmap bitmap) {
        capture(activity,secure -> bitmap,false);
    }
    void captureHardware(Activity activity, android.media.Image frame) {
        capture(activity,secure -> secure?Bitmap.createBitmap(frame.getWidth(),frame.getHeight(),Bitmap.Config.ARGB_8888)
            :ArtHardwareFrames.readback(frame),true);
    }
    private void capture(Activity activity,java.util.function.Function<Boolean,Bitmap> pixels,boolean recycle) {
        if (!ENABLED) return;
        lastFrame = android.os.SystemClock.uptimeMillis();
        long now = android.os.SystemClock.uptimeMillis();
        if (now < nextCheck) return;
        nextCheck = now + 1000;
        File request = new File(directory, "capture.request");
        File threads = new File(directory, "threads.request");
        boolean requestedThreads = THREADS && threads.isFile();
        boolean secure = ArtServices.windows.captureSecure(activity);
        if (captured && secure == lastSecure && !request.isFile() && !requestedThreads) return;
        try {
            if (!directory.isDirectory() && !directory.mkdirs()) throw new java.io.IOException("Cannot create diagnostic directory");
            File stage = new File(directory, "frame.tmp.png");
            Bitmap bitmap=pixels.apply(secure);
            try { writeFrame(stage,bitmap,secure); }
            finally { if(recycle) bitmap.recycle(); }
            if (!stage.renameTo(new File(directory, "frame.png"))) throw new java.io.IOException("Cannot publish diagnostic frame");
            File state = new File(directory,"state.tmp");
            try (Writer output = new OutputStreamWriter(new FileOutputStream(state), StandardCharsets.UTF_8)) {
                if (secure) output.write("capture=redacted\nreason=FLAG_SECURE\n");
                else {
                    output.write("activity=" + activity.getClass().getName() + "\n");
                    output.write("source=" + activity.getApplicationInfo().sourceDir + "\n");
                    output.write("uid=" + activity.getApplicationInfo().uid + "\n");
                    output.write("processStateSummaryBase64=" + ArtProcess.diagnosticStateSummary() + "\n");
                    output.write("applicationClassLoader=" + activity.getApplication().getClass().getClassLoader() + "\n");
                    output.write("activityClassLoader=" + activity.getClass().getClassLoader() + "\n");
                    android.content.Intent launch = ArtServices.activities.retainedIntent(activity);
                    output.write("intent=" + (launch == null ? "" : launch.toUri(android.content.Intent.URI_INTENT_SCHEME)) + "\n");
                    output.write("locales=" + activity.getResources().getConfiguration().getLocales().toLanguageTags() + "\n");
                    output.write("configuration=" + activity.getResources().getConfiguration() + "\n");
                    output.write("resourceMetrics=" + activity.getResources().getDisplayMetrics() + "\n");
                    output.write("systemMetrics=" + android.content.res.Resources.getSystem().getDisplayMetrics() + "\n");
                    android.util.DisplayMetrics displayMetrics = new android.util.DisplayMetrics();
                    activity.getWindowManager().getDefaultDisplay().getRealMetrics(displayMetrics);
                    output.write("realDisplayMetrics=" + displayMetrics + "\n");
                    output.write("defaultLocale=" + java.util.Locale.getDefault().toLanguageTag() + "\n");
                    dump(activity.getWindow().getDecorView(), output, 0);
                    ArtServices.windows.dumpDiagnostics(output);
                }
            }
            if (!state.renameTo(new File(directory,"state.txt"))) throw new java.io.IOException("Cannot publish diagnostic state");
            captured = true;
            lastSecure = secure;
            if (requestedThreads) {
                try (Writer output = new OutputStreamWriter(new FileOutputStream(new File(directory, "threads.txt")), StandardCharsets.UTF_8)) {
                    for (java.util.Map.Entry<Thread, StackTraceElement[]> entry : Thread.getAllStackTraces().entrySet()) {
                        output.write("\n" + entry.getKey().getName() + " " + entry.getKey().getState() + "\n");
                        for (StackTraceElement frame : entry.getValue()) output.write("  " + frame + "\n");
                    }
                }
                if (!threads.delete()) Log.w("StoneDiagnostics", "Could not clear thread dump request");
            }
            if (request.exists() && !request.delete()) Log.w("StoneDiagnostics", "Could not clear capture request");
        } catch (java.io.IOException | RuntimeException error) {
            Log.w("StoneDiagnostics", "Could not capture software frame", error);
        }
    }

    private static void writeFrame(File file, Bitmap live, boolean secure) throws java.io.IOException {
        Bitmap image = live;
        if (secure) {
            image = Bitmap.createBitmap(live.getWidth(),live.getHeight(),Bitmap.Config.ARGB_8888);
            image.eraseColor(android.graphics.Color.BLACK);
        }
        try (FileOutputStream output = new FileOutputStream(file)) {
            if (!image.compress(Bitmap.CompressFormat.PNG,100,output)) throw new java.io.IOException("PNG encoding failed");
        } finally {
            if (image != live) image.recycle();
        }
    }

    static void dump(View view, Writer output, int depth) throws java.io.IOException {
        if (view.getVisibility() != View.VISIBLE || depth > 64) return;
        String text = view instanceof TextView ? String.valueOf(((TextView) view).getText()) : String.valueOf(view.getContentDescription());
        int[] location = new int[2];
        view.getLocationOnScreen(location);
        output.write(depth + " " + view.getClass().getName() + " id=" + view.getId()
            + " bounds=" + location[0] + "," + location[1] + "," + view.getWidth() + "," + view.getHeight()
            + " clickable=" + view.isClickable() + " enabled=" + view.isEnabled()
            + " focused=" + view.isFocused() + " windowFocus=" + view.hasWindowFocus() + " text="
            + text.replace('\n', ' ').replace('\r', ' ') + "\n");
        if (view instanceof ViewGroup) {
            ViewGroup group = (ViewGroup) view;
            for (int index = 0; index < group.getChildCount(); index++) dump(group.getChildAt(index), output, depth + 1);
        }
    }
}
