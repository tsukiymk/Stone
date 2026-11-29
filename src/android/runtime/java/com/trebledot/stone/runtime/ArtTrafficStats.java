package com.trebledot.stone.runtime;

import android.content.Context;
import java.lang.reflect.Method;

/** TrafficStats initialization and explicit absence of Android traffic accounting. */
final class ArtTrafficStats {
    private ArtTrafficStats() {}

    static void initialize(Context context) throws ReflectiveOperationException {
        Method init;
        try { init = android.net.TrafficStats.class.getMethod("init", Context.class); }
        catch (NoSuchMethodException olderImage) { return; }
        init.invoke(null, context);
    }

    static Object call(Object instance, Method method, Object[] arguments) throws ReflectiveOperationException {
        switch (method.getName()) {
            case "getMobileIfaces":
                // Stone exposes no Android cellular interfaces or modem.
                return new String[0];
            case "getRateLimitCacheConfig": {
                return method.getReturnType().getConstructor(boolean.class, int.class, int.class)
                    .newInstance(false, 0, 0);
            }
            case "getUidStats":
            case "getIfaceStats":
            case "getTotalStats":
                // API 37 maps a null StatsResult to TrafficStats.UNSUPPORTED.
                // Older service contracts return the unsupported scalar directly.
                return method.getReturnType() == long.class ? Long.valueOf(-1) : null;
            default: throw new UnsupportedOperationException("ART traffic statistics service: " + method.getName());
        }
    }
}
