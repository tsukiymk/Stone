package com.trebledot.stone.nativebridge;

import android.app.Activity;
import android.os.Bundle;
import android.widget.TextView;
import android.graphics.Bitmap;
import android.graphics.Color;
import com.trebledot.stone.cit.nativejit.JitActivity;

public final class MainActivity extends Activity {
    private static native long lockBitmap(Bitmap bitmap);
    private static native int unlockBitmap(Bitmap bitmap, long pixels);
    private static native int unlockAgain(Bitmap bitmap);

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        String result = JitActivity.verify();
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
        text.setText("PASS native bridge\n\n" + result + "\n\nJava callback, exception, native thread and Bitmap pixels verified");
        setContentView(text);
        android.util.Log.i("StoneNativeBridgeTest", "PASS native bridge JNI");
    }
}
