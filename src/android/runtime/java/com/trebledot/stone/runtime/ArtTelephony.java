package com.trebledot.stone.runtime;

import android.os.IBinder;
import android.os.IInterface;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;
import java.util.Objects;

/** Listener lifetime on a host without an Android modem or telephony provider. */
final class ArtTelephony {
    private final String owner;
    private final Map<IBinder, Registration> listeners = new HashMap<>();
    private static final class Registration {
        final IInterface callback;
        final int subscription;
        final int[] events;
        Registration(IInterface callback, int subscription, int[] events) {
            this.callback = callback; this.subscription = subscription; this.events = events.clone();
        }
    }
    ArtTelephony(ArtPackage apk) throws ReflectiveOperationException {
        owner = apk.applicationInfo.packageName;
        Class<?> initializer = Class.forName("android.telephony.TelephonyFrameworkInitializer");
        if (initializer.getMethod("getTelephonyServiceManager").invoke(null) == null) {
            Class<?> manager = Class.forName("android.os.TelephonyServiceManager");
            initializer.getMethod("setTelephonyServiceManager", manager).invoke(null, manager.getConstructor().newInstance());
        }
    }
    synchronized Object call(Object instance, Method method, Object[] args) {
        if (!method.getName().equals("listenWithEventList"))
            throw new UnsupportedOperationException("ART telephony registry: " + method.getName());
        if (!owner.equals(args[3])) throw new SecurityException("Telephony listener package mismatch");
        IInterface callback = Objects.requireNonNull((IInterface) args[5]);
        IBinder token = Objects.requireNonNull(callback.asBinder());
        int[] events = Objects.requireNonNull((int[]) args[6]);
        if (events.length == 0) { listeners.remove(token); return null; }
        for (int event : events) {
            if (event != 1 && event != 9)
                throw new UnsupportedOperationException("Telephony listener event is not connected: " + event);
        }
        // TelephonyManager passes false when its actual phone provider is
        // absent. Retain the listener without fabricating signal/service data.
        if ((Boolean) args[7]) throw new UnsupportedOperationException("Android modem state is unavailable");
        if (!listeners.containsKey(token) && listeners.size() >= 1024)
            throw new IllegalStateException("Too many telephony listeners");
        listeners.put(token, new Registration(callback, (Integer) args[2], events));
        return null;
    }
}
