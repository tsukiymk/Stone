package com.trebledot.stone.runtime;

import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.os.IInterface;

/** Enqueues image component callbacks before Application attachment completes. */
final class ArtApplicationDispatcher {
    private final Object thread;
    ArtApplicationDispatcher(Object thread) { this.thread = thread; }
    void scheduleService(String name, Class<?>[] signature, Object... args) throws ReflectiveOperationException {
        ArtApplication.scheduleService(thread, name, signature, args);
    }
    void scheduleReceiver(ActivityInfo info, Intent intent, int uid, String sender) throws ReflectiveOperationException {
        ArtApplication.scheduleReceiver(thread, info, intent, uid, sender);
    }
    void scheduleRegisteredReceiver(IInterface receiver, Intent intent, int uid, String sender, boolean initial)
            throws ReflectiveOperationException {
        ArtApplication.scheduleRegisteredReceiver(thread, receiver, intent, uid, sender, initial);
    }
    void scheduleRegisteredReceiver(IInterface receiver, Intent intent, int uid, String sender)
            throws ReflectiveOperationException {
        scheduleRegisteredReceiver(receiver, intent, uid, sender, false);
    }
}
