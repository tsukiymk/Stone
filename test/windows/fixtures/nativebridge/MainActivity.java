package com.trebledot.stone.nativebridge;

import android.app.Activity;
import android.os.Bundle;
import android.widget.TextView;
import com.trebledot.stone.cit.nativejit.JitActivity;

public final class MainActivity extends Activity {
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        String result = JitActivity.verify();
        TextView text = new TextView(this);
        text.setPadding(16, 24, 16, 16);
        text.setTextSize(20);
        text.setText("PASS native bridge\n\n" + result + "\n\nJava callback, exception and native thread verified");
        setContentView(text);
        android.util.Log.i("StoneNativeBridgeTest", "PASS native bridge JNI");
    }
}
