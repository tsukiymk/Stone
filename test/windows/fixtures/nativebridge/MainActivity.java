package com.trebledot.stone.nativebridge;

import android.app.Activity;
import android.os.Bundle;
import android.widget.TextView;
import android.graphics.Bitmap;
import android.graphics.Color;
import com.trebledot.stone.cit.nativejit.JitActivity;

public final class MainActivity extends Activity {
    public static final class CreationInstrumentation extends android.app.Instrumentation {
        static Activity creating;
        static int recreations;
        @Override public void callActivityOnCreate(Activity activity, Bundle state) {
            if (creating != null) throw new AssertionError("Reentrant Activity creation");
            creating = activity;
            try { super.callActivityOnCreate(activity, state); }
            finally { creating = null; }
        }
    }

    public static final class RecreationActivity extends Activity {
        @Override public void onCreate(Bundle state) {
            if (CreationInstrumentation.creating != this)
                throw new AssertionError("Recreation bypassed application Instrumentation");
            super.onCreate(state);
            if (state == null) {
                if (++CreationInstrumentation.recreations != 1) throw new AssertionError("Missing recreation state");
                new android.os.Handler(getMainLooper()).post(this::recreate);
            } else {
                if (state.getInt("stone-state") != 37 || ++CreationInstrumentation.recreations != 2)
                    throw new AssertionError("Recreation lost saved state or repeated creation");
                new android.os.Handler(getMainLooper()).post(() -> {
                    android.util.Log.i("StoneNativeBridgeTest", "PASS application Instrumentation create and recreate hooks with saved state");
                    finish();
                });
            }
        }
        @Override protected void onSaveInstanceState(Bundle state) {
            super.onSaveInstanceState(state);
            state.putInt("stone-state", 37);
        }
    }
    public static class UnsupportedService extends android.app.Service {
        static int created;
        @Override public void onCreate() { super.onCreate(); created++; }
        @Override public android.os.IBinder onBind(android.content.Intent intent) {
            throw new AssertionError("Unsupported Service process was replaced by a local Service");
        }
    }
    public static final class RemoteService extends UnsupportedService { }
    public static final class IsolatedService extends UnsupportedService { }

    private void verifyUnsupportedServiceBindings() {
        int[] callbacks = {0};
        android.content.ServiceConnection connection = new android.content.ServiceConnection() {
            @Override public void onServiceConnected(android.content.ComponentName name, android.os.IBinder binder) { callbacks[0]++; }
            @Override public void onServiceDisconnected(android.content.ComponentName name) { callbacks[0]++; }
            @Override public void onNullBinding(android.content.ComponentName name) { callbacks[0]++; }
            @Override public void onBindingDied(android.content.ComponentName name) { callbacks[0]++; }
        };
        for (Class<?> service : new Class<?>[]{RemoteService.class, IsolatedService.class}) {
            android.content.Intent intent = new android.content.Intent(this, service);
            if (bindService(intent, connection, BIND_AUTO_CREATE))
                throw new AssertionError("Unsupported process binding reported success");
            try {
                startService(intent);
                throw new AssertionError("Unsupported process startup reported success");
            } catch (UnsupportedOperationException expected) { }
        }
        new android.os.Handler(getMainLooper()).postDelayed(() -> {
            if (callbacks[0] != 0 || UnsupportedService.created != 0)
                throw new AssertionError("Failed binding created a Service or delivered a callback");
            android.util.Log.i("StoneNativeBridgeTest", "PASS unsupported remote and isolated Service bindings fail without callbacks or local substitutes");
        }, 500);
    }

    private static void verifyPictureRecording() {
        android.graphics.Picture picture = new android.graphics.Picture();
        android.graphics.Canvas recording = picture.beginRecording(4, 4);
        recording.drawColor(0xff123456);
        android.graphics.Paint paint = new android.graphics.Paint();
        paint.setColor(0xff987654);
        recording.drawRect(0, 0, 2, 2, paint);
        picture.endRecording();
        android.graphics.Picture copy = new android.graphics.Picture(picture);
        if (copy.getWidth() != 4 || copy.getHeight() != 4)
            throw new AssertionError("Image Picture lost recorded dimensions");
        Bitmap target = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888);
        new android.graphics.Canvas(target).drawPicture(copy);
        if (target.getPixel(0, 0) != 0xff987654 || target.getPixel(3, 3) != 0xff123456)
            throw new AssertionError("Image Picture did not replay recorded Canvas pixels");
        target.recycle();
        android.util.Log.i("StoneNativeBridgeTest", "PASS image Picture recording, copy, dimensions and actual Canvas pixels");
    }

    private void verifyDisplayConfiguration() {
        for (android.content.res.Resources resources : new android.content.res.Resources[]{
                android.content.res.Resources.getSystem(), getApplicationContext().getResources(), getResources()}) {
            android.util.DisplayMetrics before = new android.util.DisplayMetrics();
            before.setTo(resources.getDisplayMetrics());
            if (before.widthPixels <= 0 || before.heightPixels <= 0 || before.density <= 0)
                throw new AssertionError("Initial resource display metrics are invalid: " + before);
            resources.updateConfiguration(new android.content.res.Configuration(resources.getConfiguration()), null);
            android.util.DisplayMetrics after = resources.getDisplayMetrics();
            if (after.widthPixels != before.widthPixels || after.heightPixels != before.heightPixels
                    || after.density != before.density || after.scaledDensity != before.scaledDensity)
                throw new AssertionError("Resource configuration update lost metrics: " + before + " -> " + after);
        }
        android.util.Log.i("StoneNativeBridgeTest", "PASS resource configuration updates preserve window dimensions and density");
    }

    private void verifyRepeatedInflation(int batch) {
        android.view.LayoutInflater inflater = getLayoutInflater().cloneInContext(this);
        for (int index = 0; index < 128; index++) {
            android.view.View root = inflater.inflate(android.R.layout.simple_list_item_2, null, false);
            if (!(root instanceof android.view.ViewGroup) || ((android.view.ViewGroup)root).getChildCount() != 2
                    || !(root.findViewById(android.R.id.text1) instanceof TextView)
                    || !(root.findViewById(android.R.id.text2) instanceof TextView))
                throw new AssertionError("Repeated XML inflation lost children at " + batch + ":" + index);
        }
        if (batch < 31) new android.os.Handler(getMainLooper()).post(() -> verifyRepeatedInflation(batch + 1));
        else android.util.Log.i("StoneNativeBridgeTest", "PASS repeated image XML inflation preserves both children and resource IDs across JIT warmup");
    }

    private void verifyResourceIdentity() {
        android.content.res.Resources app = getApplication().getResources();
        int id = app.getIdentifier("resource_identity", "raw", getPackageName());
        if (id == 0) throw new AssertionError("Missing resource identity fixture");
        android.util.TypedValue applicationValue = new android.util.TypedValue();
        android.util.TypedValue activityValue = new android.util.TypedValue();
        app.getValue(id, applicationValue, true);
        getResources().getValue(id, activityValue, true);
        if (applicationValue.assetCookie != activityValue.assetCookie || applicationValue.data != activityValue.data)
            throw new AssertionError("Application wrapper and Activity changed APK resource identity: "
                + applicationValue.assetCookie + ":" + applicationValue.data + " -> "
                + activityValue.assetCookie + ":" + activityValue.data);
        try {
            Class<?> impl = Class.forName("android.content.res.ResourcesImpl");
            java.lang.reflect.Field field = impl.getDeclaredField("sPreloadedDrawables");
            field.setAccessible(true);
            @SuppressWarnings("unchecked")
            android.util.LongSparseArray<android.graphics.drawable.Drawable.ConstantState>[] caches =
                (android.util.LongSparseArray<android.graphics.drawable.Drawable.ConstantState>[])field.get(null);
            android.util.LongSparseArray<android.graphics.drawable.Drawable.ConstantState> cache =
                caches[getResources().getConfiguration().getLayoutDirection()];
            long key = ((long)applicationValue.assetCookie << 32) | applicationValue.data;
            android.graphics.drawable.Drawable.ConstantState previous = cache.get(key);
            cache.put(key, new android.graphics.drawable.ColorDrawable(0xff654321).getConstantState());
            try {
                android.graphics.drawable.Drawable actual = getDrawable(id);
                if (!(actual instanceof android.graphics.drawable.ColorDrawable)
                        || ((android.graphics.drawable.ColorDrawable)actual).getColor() != 0xff654321)
                    throw new AssertionError("Activity missed Application's preloaded drawable");
            } finally { if (previous == null) cache.remove(key); else cache.put(key, previous); }
        } catch (ReflectiveOperationException error) { throw new AssertionError("Cannot verify preloaded resource identity", error); }
        android.util.Log.i("StoneNativeBridgeTest", "PASS wrapped Application and Activity preserve APK resource cookie and actual preloaded drawable");
    }
    public static final class BootstrapService extends android.app.Service {
        static int created, destroyed;
        @Override public void onCreate() {
            super.onCreate();
            if (!BootstrapApplication.initialized) throw new AssertionError("Service ran before Application.onCreate");
            created++;
        }
        @Override public android.os.IBinder onBind(android.content.Intent intent) { return new android.os.Binder(); }
        @Override public void onDestroy() { destroyed++; super.onDestroy(); }
    }
    public static final class BootstrapApplication extends android.app.Application {
        private android.content.res.Resources wrappedResources;
        @Override public android.content.res.Resources getResources() {
            if (wrappedResources == null) {
                android.content.res.Resources base = super.getResources();
                wrappedResources = new android.content.res.Resources(base.getAssets(), base.getDisplayMetrics(), base.getConfiguration());
            }
            return wrappedResources;
        }
        static boolean initialized, connected;
        static int broadcasts;
        private android.content.Context startupContext;
        private final android.content.BroadcastReceiver receiver = new android.content.BroadcastReceiver() {
            @Override public void onReceive(android.content.Context context, android.content.Intent intent) { broadcasts++; }
        };
        private final android.content.ServiceConnection connection = new android.content.ServiceConnection() {
            @Override public void onServiceConnected(android.content.ComponentName name, android.os.IBinder binder) {
                if (!initialized || binder == null || BootstrapService.created != 1)
                    throw new AssertionError("Bootstrap Service binding was not dispatched through ActivityThread");
                connected = true;
            }
            @Override public void onServiceDisconnected(android.content.ComponentName name) { }
        };
        @Override protected void attachBaseContext(android.content.Context base) {
            super.attachBaseContext(base);
            startupContext = base.createConfigurationContext(new android.content.res.Configuration(base.getResources().getConfiguration()));
            String action = getPackageName() + ".BOOTSTRAP";
            startupContext.registerReceiver(receiver, new android.content.IntentFilter(action));
            startupContext.sendBroadcast(new android.content.Intent(action).setPackage(getPackageName()));
            startupContext.sendBroadcast(new android.content.Intent(action).setPackage(getPackageName()), android.Manifest.permission.INTERNET);
            startupContext.sendBroadcast(new android.content.Intent(action).setPackage(getPackageName()), "stone.nativebridge.MISSING_PERMISSION");
            if (!startupContext.bindService(new android.content.Intent(this, BootstrapService.class), connection, BIND_AUTO_CREATE))
                throw new AssertionError("Service binding during Application attachment failed");
        }
        @Override public void onCreate() {
            super.onCreate(); initialized = true;
            try {
                Class<?> type = Class.forName("android.app.ActivityThread");
                java.lang.reflect.Method current = type.getDeclaredMethod("currentActivityThread");
                current.setAccessible(true);
                java.lang.reflect.Field instrumentation = type.getDeclaredField("mInstrumentation");
                instrumentation.setAccessible(true);
                instrumentation.set(current.invoke(null), new CreationInstrumentation());
            } catch (ReflectiveOperationException error) { throw new AssertionError("Cannot install application Instrumentation", error); }
        }
        void verifyAndRelease() {
            if (!connected || broadcasts != 2) throw new AssertionError("Bootstrap component callbacks or permission filtering changed");
            startupContext.unbindService(connection); startupContext.unregisterReceiver(receiver);
            new android.os.Handler(getMainLooper()).postDelayed(() -> {
                if (BootstrapService.destroyed != 1) throw new AssertionError("Bootstrap Service did not stop after unbind");
                android.util.Log.i("StoneNativeBridgeTest", "PASS Service and broadcast during Application attachment, actual callbacks and cleanup");
            }, 500);
        }
    }
    private static final Object REFLECTION_VALUE = new Object();
    private static native long lockBitmap(Bitmap bitmap);
    private static native int unlockBitmap(Bitmap bitmap, long pixels);
    private static native int unlockAgain(Bitmap bitmap);
    private static native int methodOriginal();
    private static native int methodReplacement();
    private static native long methodView(java.lang.reflect.Method method);
    private static native long methodEntry(long method);
    private static native void replaceMethod(long method, long entry);
    private static native int installSignalHook();
    private static native int restoreSignalHook();
    private static native int raiseSignal();
    private static native int signalHits();
    private static native void nativeLoad(String name, boolean absolute);
    private static native long nativeAsset(android.content.res.AssetManager manager, int mode);
    private static native int nativeMath();

    private static void verifyThreadPriority() {
        int tid = android.os.Process.myTid(), original = android.os.Process.getThreadPriority(tid);
        int javaPriority = Thread.currentThread().getPriority();
        try {
            android.os.Process.setThreadPriority(tid, 5);
            if (android.os.Process.getThreadPriority(tid) != 5 || Thread.currentThread().getPriority() != javaPriority)
                throw new AssertionError("Process thread niceness changed Java's cached priority");
            try { android.os.Process.setThreadPriority(tid, 20); throw new AssertionError("Invalid niceness accepted"); }
            catch (IllegalArgumentException expected) { }
            try { android.os.Process.setThreadPriority(Integer.MIN_VALUE, 5); throw new AssertionError("Unknown thread accepted"); }
            catch (IllegalArgumentException expected) { }
        } finally { android.os.Process.setThreadPriority(tid, original); }
        android.util.Log.i("StoneNativeBridgeTest", "PASS process thread niceness, invalid range and thread rejection");
    }

    private static final class SignalListener extends android.telephony.TelephonyCallback
            implements android.telephony.TelephonyCallback.SignalStrengthsListener {
        int calls;
        @Override public void onSignalStrengthsChanged(android.telephony.SignalStrength strength) { calls++; }
    }
    private void verifyNoModemListener() {
        if (getPackageManager().hasSystemFeature(android.content.pm.PackageManager.FEATURE_TELEPHONY))
            throw new AssertionError("Host without an Android modem advertised telephony hardware");
        android.telephony.TelephonyManager phone = getSystemService(android.telephony.TelephonyManager.class);
        SignalListener callback = new SignalListener();
        for (int i = 0; i < 2; i++) {
            phone.registerTelephonyCallback(Runnable::run, callback);
            phone.unregisterTelephonyCallback(callback);
        }
        if (callback.calls != 0) throw new AssertionError("Telephony registry fabricated modem signal data");
        android.util.Log.i("StoneNativeBridgeTest", "PASS no-modem telephony listener registration and removal");
    }

    private static void dispatchNullInterface(Runnable callback) { callback.run(); }
    private static void verifySignals() {
        if (installSignalHook() != 0) throw new AssertionError("Cannot install translated signal handlers");
        try {
            int raised = raiseSignal(), hits = signalHits();
            if (raised != 0 || hits != 1) throw new AssertionError("Translated SIGUSR1 was not delivered: raise=" + raised + " hits=" + hits);
            try {
                dispatchNullInterface(null);
                throw new AssertionError("Image ART lost its null-pointer exception");
            } catch (NullPointerException expected) { }
            if (signalHits() != 1) throw new AssertionError("ARM64 user handler intercepted an ART implicit null check");
        } finally {
            if (restoreSignalHook() != 0) throw new AssertionError("Cannot restore translated signal handlers");
        }
        android.util.Log.i("StoneNativeBridgeTest", "PASS translated SIGUSR1 and x64 ART implicit-null sigchain");
    }

    private void verifyProcessStart(boolean drawn) {
        android.app.ActivityManager manager = getSystemService(android.app.ActivityManager.class);
        java.util.List<android.app.ApplicationStartInfo> records = manager.getHistoricalProcessStartReasons(1);
        if (records.size() != 1) throw new AssertionError("Current process start record is missing");
        android.app.ApplicationStartInfo info = records.get(0);
        if (info.getPid() != android.os.Process.myPid() || info.getRealUid() != android.os.Process.myUid()
                || !getPackageName().equals(info.getProcessName())) throw new AssertionError("Process start identity changed");
        if (info.getStartupState() != (drawn ? 2 : 0)) throw new AssertionError("Process startup state did not follow presentation");
        java.util.Map<Integer,Long> timestamps = info.getStartupTimestamps();
        if (!timestamps.containsKey(0) || !timestamps.containsKey(3) || timestamps.get(3) < timestamps.get(0)
                || (drawn && (!timestamps.containsKey(4) || timestamps.get(4) < timestamps.get(3))))
            throw new AssertionError("Process start milestones are inconsistent");
        timestamps.clear();
        if (manager.getHistoricalProcessStartReasons(0).get(0).getStartupTimestamps().isEmpty())
            throw new AssertionError("Caller mutated retained process start state");
        try {
            manager.getHistoricalProcessStartReasons(-1);
            throw new AssertionError("Negative process record limit was accepted");
        } catch (IllegalArgumentException expected) { }
        android.util.Log.i("StoneNativeBridgeTest", "PASS actual process start identity and milestones drawn=" + drawn);
    }

    private static void verifyMethodView() throws ReflectiveOperationException {
        if (methodOriginal() != 41 || methodReplacement() != 42) throw new AssertionError("Original JNI targets failed");
        long original = methodView(MainActivity.class.getDeclaredMethod("methodOriginal"));
        long replacement = methodView(MainActivity.class.getDeclaredMethod("methodReplacement"));
        long saved = methodEntry(original), target = methodEntry(replacement);
        replaceMethod(original, target);
        if (methodOriginal() != 42) throw new AssertionError("Native method view did not publish JNI replacement");
        try {
            replaceMethod(original, 0);
            throw new AssertionError("Native method view accepted a non-executable target");
        } catch (UnsatisfiedLinkError expected) { }
        if (methodOriginal() != 42) throw new AssertionError("Rejected method update changed live JNI code");
        replaceMethod(original, saved);
        if (methodOriginal() != 41) throw new AssertionError("Native method entry did not restore");
        android.util.Log.i("StoneNativeBridgeTest", "PASS translated native method view, replacement, invalid target rollback and restore");
    }

    private static void verifyLocalSocket() throws Exception {
        String name = "stone.nativebridge." + System.nanoTime();
        try (android.net.LocalServerSocket server = new android.net.LocalServerSocket(name)) {
            try {
                android.net.LocalServerSocket duplicate = new android.net.LocalServerSocket(name);
                duplicate.close();
                throw new AssertionError("Image LocalSocket allowed a duplicate abstract bind");
            } catch (java.io.IOException expected) { }
        }
        try (android.net.LocalServerSocket rebound = new android.net.LocalServerSocket(name)) { }
        android.util.Log.i("StoneNativeBridgeTest", "PASS image LocalSocket abstract bind, exclusivity and rebind");
    }

    private void verifyFileObserverFailure() throws Exception {
        java.io.File directory = new java.io.File(getCacheDir(), "observer-" + System.nanoTime());
        java.io.File child = new java.io.File(directory, "created");
        java.util.concurrent.CountDownLatch delivered = new java.util.concurrent.CountDownLatch(1);
        android.os.FileObserver observer = new android.os.FileObserver(directory, android.os.FileObserver.CREATE) {
            @Override public void onEvent(int event, String path) {
                if ((event & CREATE) != 0 && "created".equals(path)) delivered.countDown();
            }
        };
        try {
            observer.startWatching();
            observer.stopWatching();
            if (!directory.mkdir()) throw new AssertionError("Cannot create observer test directory");
            observer.startWatching();
            if (!child.createNewFile() || !delivered.await(5, java.util.concurrent.TimeUnit.SECONDS))
                throw new AssertionError("FileObserver did not recover after a missing-directory watch");
            android.os.FileObserver regular = new android.os.FileObserver(child, android.os.FileObserver.CREATE) {
                @Override public void onEvent(int event, String path) { throw new AssertionError("Invented file watch event"); }
            };
            try { regular.startWatching(); } finally { regular.stopWatching(); }
        } finally {
            observer.stopWatching(); child.delete(); directory.delete();
        }
        android.util.Log.i("StoneNativeBridgeTest", "PASS image FileObserver missing-directory failure and real callback after restart");
    }

    private void verifyLocalTransactions() {
        java.util.concurrent.atomic.AtomicInteger calls = new java.util.concurrent.atomic.AtomicInteger();
        java.util.concurrent.Executor inline = Runnable::run;
        try (android.view.SurfaceControl.Transaction transaction = new android.view.SurfaceControl.Transaction()) {
            transaction.addTransactionCommittedListener(inline, () -> {
                calls.incrementAndGet();
                transaction.addTransactionCommittedListener(inline, calls::incrementAndGet);
            });
            if (calls.get() != 0) throw new AssertionError("Transaction listener ran before apply");
            transaction.apply();
            if (calls.get() != 1) throw new AssertionError("Transaction commit callback failed");
            transaction.apply();
            transaction.apply();
            if (calls.get() != 2) throw new AssertionError("Transaction callback was repeated or lost");
        }
        try (android.view.SurfaceControl.Transaction destination = new android.view.SurfaceControl.Transaction();
             android.view.SurfaceControl.Transaction source = new android.view.SurfaceControl.Transaction()) {
            source.addTransactionCommittedListener(inline, () -> calls.addAndGet(10));
            destination.addTransactionCommittedListener(inline, () -> calls.addAndGet(100));
            destination.merge(source);
            source.apply();
            if (calls.get() != 2) throw new AssertionError("Merged source retained its listeners");
            destination.apply();
            if (calls.get() != 112) throw new AssertionError("Merged transaction callbacks failed");
        }
        try (android.view.SurfaceControl.Transaction cancelled = new android.view.SurfaceControl.Transaction()) {
            cancelled.addTransactionCommittedListener(inline, calls::incrementAndGet);
            try {
                java.lang.reflect.Method clear = cancelled.getClass().getDeclaredMethod("clear");
                clear.setAccessible(true);
                clear.invoke(cancelled);
            } catch (ReflectiveOperationException error) { throw new AssertionError("Cannot clear local transaction", error); }
            cancelled.apply();
            cancelled.addTransactionCommittedListener(inline, calls::incrementAndGet);
        }
        if (calls.get() != 112) throw new AssertionError("Cleared or closed transaction invoked a listener");
        for (int index = 0; index < 5000; ++index) {
            try (android.view.SurfaceControl.Transaction released = new android.view.SurfaceControl.Transaction()) {
                released.addTransactionCommittedListener(inline, calls::incrementAndGet);
            }
        }
        if (calls.get() != 112) throw new AssertionError("Explicit transaction close committed its listeners");
        android.os.Parcel parcel = android.os.Parcel.obtain();
        try (android.view.SurfaceControl.Transaction local = new android.view.SurfaceControl.Transaction()) {
            local.addTransactionCommittedListener(inline, calls::incrementAndGet);
            try {
                local.writeToParcel(parcel, 0);
                throw new AssertionError("Transaction parcel transport claimed success");
            } catch (UnsupportedOperationException expected) { }
            local.apply();
            if (calls.get() != 113) throw new AssertionError("Failed parcel transport lost its local callback");
        } finally { parcel.recycle(); }
        try {
            android.view.SurfaceControl unsupported = new android.view.SurfaceControl.Builder()
                .setName("stone-unsupported-compositor-layer").setBufferSize(1, 1).build();
            unsupported.release();
            throw new AssertionError("SurfaceControl compositor layer creation claimed success");
        } catch (UnsupportedOperationException expected) { }
        try {
            java.lang.reflect.Method apply = android.view.SurfaceControl.class.getDeclaredMethod(
                "nativeApplyTransaction", long.class, boolean.class, boolean.class);
            apply.setAccessible(true);
            try { apply.invoke(null, 0L, false, false); throw new AssertionError("Unowned transaction accepted"); }
            catch (java.lang.reflect.InvocationTargetException expected) {
                if (!(expected.getCause() instanceof UnsupportedOperationException)) throw new AssertionError(expected);
            }
        } catch (ReflectiveOperationException error) { throw new AssertionError("Cannot check transaction ownership", error); }
        android.util.Log.i("StoneNativeBridgeTest", "PASS local transactions: deferred/once/reentrant callbacks, merge, clear, close and ownership");
    }

    @Override public void onCreate(Bundle state) {
        if (CreationInstrumentation.creating != this)
            throw new AssertionError("Initial Activity bypassed application Instrumentation");
        super.onCreate(state);
        verifyResourceIdentity();
        verifyProcessStart(false);
        verifyUnsupportedServiceBindings();
        verifyPictureRecording();
        verifyDisplayConfiguration();
        verifyLocalTransactions();
        verifyNoModemListener();
        verifyThreadPriority();
        long nativeSize = android.os.Debug.getNativeHeapSize();
        long nativeAllocated = android.os.Debug.getNativeHeapAllocatedSize();
        long nativeFree = android.os.Debug.getNativeHeapFreeSize();
        if (nativeSize <= 0 || nativeAllocated <= 0 || nativeFree < 0)
            throw new AssertionError("Image Debug native heap statistics are unavailable");
        android.util.Log.i("StoneNativeBridgeTest", "PASS image Debug native heap size=" + nativeSize
            + " allocated=" + nativeAllocated + " free=" + nativeFree);
        if (android.net.TrafficStats.getMobileRxBytes() != 0 || android.net.TrafficStats.getMobileTxBytes() != 0
                || android.net.TrafficStats.getMobileRxPackets() != 0 || android.net.TrafficStats.getMobileTxPackets() != 0
                || android.net.TrafficStats.getTotalRxBytes() != android.net.TrafficStats.UNSUPPORTED
                || android.net.TrafficStats.getUidTxBytes(android.os.Process.myUid()) != android.net.TrafficStats.UNSUPPORTED
                || android.net.TrafficStats.getRxBytes("stone-missing-interface") != android.net.TrafficStats.UNSUPPORTED)
            throw new AssertionError("TrafficStats invented accounting data or cellular interfaces");
        android.util.Log.i("StoneNativeBridgeTest", "PASS image TrafficStats initialization, no mobile interfaces and unsupported counters");
        if (getContentResolver().query(android.net.Uri.parse("content://stone.nativebridge.missing/provider"), null, null, null, null) != null)
            throw new AssertionError("An absent ContentProvider returned invented content");
        android.util.Log.i("StoneNativeBridgeTest", "PASS absent ContentProvider query returns null");
        new android.os.Handler(getMainLooper()).postDelayed(() -> verifyProcessStart(true), 1000);
        new android.os.Handler(getMainLooper()).postDelayed(() -> ((BootstrapApplication)getApplication()).verifyAndRelease(), 1200);
        new android.os.Handler(getMainLooper()).postDelayed(() ->
            startActivity(new android.content.Intent(this, RecreationActivity.class)), 2500);
        new android.os.Handler(getMainLooper()).postDelayed(() -> verifyRepeatedInflation(0), 4000);
        try {
            Class<?> vmType = Class.forName("dalvik.system.VMRuntime");
            Object vm = vmType.getMethod("getRuntime").invoke(null);
            int sdk = (Integer) vmType.getMethod("getTargetSdkVersion").invoke(vm);
            if (sdk != getApplicationInfo().targetSdkVersion) throw new AssertionError("ART manifest target SDK mismatch");
            java.lang.reflect.Field field = MainActivity.class.getDeclaredField("REFLECTION_VALUE");
            field.setAccessible(true);
            if (!field.isAccessible()) throw new AssertionError("Image reflection accessible override was lost");
            Object value = new Object();
            field.set(null, value);
            if (field.get(null) != value) throw new AssertionError("Image reflective final field update was lost");
            android.util.Log.i("StoneNativeBridgeTest", "PASS image accessible final field reflection");
        } catch (ReflectiveOperationException error) { throw new AssertionError("Image reflection failed", error); }
        try { verifyFileObserverFailure(); }
        catch (Exception error) { throw new AssertionError("Image FileObserver failed", error); }
        try { verifyLocalSocket(); }
        catch (Exception error) { throw new AssertionError("Image LocalSocket failed", error); }
        String result = JitActivity.verify();
        int math = nativeMath();
        if (math < 0) throw new AssertionError("ARM64 binary128 math provider changed the ABI or result");
        android.util.Log.i("StoneNativeBridgeTest", math == 1 ? "PASS ARM64 binary128 floorl/sincosl through optional provider"
            : "SKIP optional ARM64 binary128 math provider");
        nativeLoad("native_jit_test", false);
        nativeLoad(new java.io.File(getApplicationInfo().nativeLibraryDir, "libnative_jit_test.so").getPath(), true);
        try {
            nativeLoad("stone_missing_native_bridge_fixture", false);
            throw new AssertionError("Native System.loadLibrary accepted a missing library");
        } catch (UnsatisfiedLinkError expected) { }
        android.util.Log.i("StoneNativeBridgeTest", "PASS native JNI System.load/loadLibrary and missing-library exception");
        try {
            byte[] bytes;
            try (java.io.InputStream input = getAssets().open("native-check.txt");
                 java.io.ByteArrayOutputStream output = new java.io.ByteArrayOutputStream()) {
                byte[] chunk = new byte[64];
                for (int count; (count = input.read(chunk)) != -1;) output.write(chunk, 0, count);
                bytes = output.toByteArray();
            }
            long expected = ((long) bytes.length << 32) | ((long)bytes[0]&255) | (((long)bytes[1]&255)<<8)
                | (((long)bytes[2]&255)<<16) | (((long)bytes[3]&255)<<24);
            if (nativeAsset(getAssets(), 0) != expected || nativeAsset(getAssets(), 2) != -1)
                throw new AssertionError("Native image asset bytes, cursor or missing-file behavior changed");
            try {
                nativeAsset(getAssets(), 1);
                throw new AssertionError("Closed native asset buffer remained readable");
            } catch (UnsatisfiedLinkError expectedFailure) { }
            android.util.Log.i("StoneNativeBridgeTest", "PASS image assets, read/seek/buffer bytes, missing file and closed-buffer rejection");
        } catch (java.io.IOException error) { throw new AssertionError("Cannot read fixture asset", error); }
        try { verifyMethodView(); }
        catch (ReflectiveOperationException error) { throw new AssertionError("Native method view failed", error); }
        verifySignals();
        Bitmap bitmap = Bitmap.createBitmap(2, 2, Bitmap.Config.ARGB_8888);
        bitmap.eraseColor(Color.BLUE);
        long pixels = lockBitmap(bitmap);
        if (pixels == 0 || unlockBitmap(bitmap, pixels) != 42 || bitmap.getPixel(0, 0) != 0xff345678)
            throw new AssertionError("Translated Bitmap pixel ownership or writeback failed");
        if (lockBitmap(null) != 0 || unlockAgain(bitmap) != -1 || unlockAgain(null) != -1)
            throw new AssertionError("Bitmap bridge accepted an invalid lock/unlock");
        bitmap.recycle();
        android.util.Log.i("StoneNativeBridgeTest", "PASS translated Bitmap NDK pixels across JNI calls");
        TextView text = new TextView(this);
        text.setPadding(16, 24, 16, 16);
        text.setTextSize(20);
        text.setContentSensitivity(android.view.View.CONTENT_SENSITIVITY_SENSITIVE);
        text.setText("PASS native bridge\n\n" + result + "\n\nJava callback, exception, native thread and Bitmap pixels verified");
        setContentView(text);
        android.util.Log.i("StoneNativeBridgeTest", "PASS native bridge JNI");
    }
}
