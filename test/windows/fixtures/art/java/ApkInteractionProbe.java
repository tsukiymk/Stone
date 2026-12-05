package com.trebledot.stone.probe;

import android.app.Activity;
import android.content.res.AssetManager;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.widget.TextView;
import com.trebledot.stone.runtime.ArtBoot;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.ArrayDeque;
import org.json.JSONObject;
import org.json.JSONArray;

/** Explicit test executable endpoint. Normal StoneClient never loads this probe. */
public final class ApkInteractionProbe {
    private static native long windowSize();
    private static native int captureProtection();
    private static native boolean tap(int x, int y, int width, int height);
    private static native boolean text(String value);
    private static native boolean key(int value);
    private static native boolean closeWindow();
    private static final int MAX_REQUEST = 4096;
    private static final String SESSION = UUID.randomUUID().toString();
    private static long inputGeneration;
    private static DrawObservation drawObservation;

    private static final class Command {
        long id;
        String action, value, expectedText;
        int x, y, width, height, key;
        boolean rendered;
    }
    private static long integer(JSONObject object, String name) throws Exception {
        Object value = object.get(name);
        if (!(value instanceof Integer) && !(value instanceof Long)) throw new IllegalArgumentException("integer required: " + name);
        return ((Number)value).longValue();
    }
    private static String string(JSONObject object, String name) throws Exception {
        Object value=object.get(name);
        if (!(value instanceof String)) throw new IllegalArgumentException("string required: " + name);
        return (String)value;
    }
    private static Command decode(JSONObject object, int width, int height) throws Exception {
        if (integer(object,"version") != 1 || !SESSION.equals(string(object,"session")))
            throw new IllegalArgumentException("wrong protocol version or session");
        Command command = new Command();
        command.id = integer(object,"id");
        if (command.id <= 0 || command.id > Integer.MAX_VALUE) throw new IllegalArgumentException("invalid id");
        command.action = string(object,"action");
        switch (command.action) {
            case "tap": {
                long x=integer(object,"x"), y=integer(object,"y");
                if (integer(object,"width") != width || integer(object,"height") != height
                        || width <= 0 || height <= 0 || x < 0 || y < 0 || x >= width || y >= height)
                    throw new IllegalArgumentException("invalid or stale tap coordinates");
                command.x=(int)x; command.y=(int)y; command.width=width; command.height=height;
                break;
            }
            case "text":
                command.value = string(object,"text");
                if (command.value.isEmpty() || command.value.length() > 256) throw new IllegalArgumentException("invalid text length");
                for (int i=0;i<command.value.length();i++) {
                    char c=command.value.charAt(i);
                    if (c < 32 || c == 127 || Character.isLowSurrogate(c)) throw new IllegalArgumentException("invalid text character");
                    if (Character.isHighSurrogate(c)) {
                        if (++i >= command.value.length() || !Character.isLowSurrogate(command.value.charAt(i)))
                            throw new IllegalArgumentException("unpaired text surrogate");
                    }
                }
                break;
            case "key": {
                long value=integer(object,"key");
                if (value != 8 && value != 13 && value != 27 && (value < 37 || value > 40))
                    throw new IllegalArgumentException("unsupported test key");
                command.key=(int)value;
                break;
            }
            case "checkpoint":
                command.value=string(object,"activity");
                if (command.value.isEmpty() || command.value.length() > 256)
                    throw new IllegalArgumentException("invalid checkpoint Activity");
                command.expectedText=object.has("text")?string(object,"text"):null;
                if (command.expectedText != null && command.expectedText.length() > 256)
                    throw new IllegalArgumentException("invalid checkpoint text length");
                if (object.has("rendered")) {
                    Object rendered=object.get("rendered");
                    if (!(rendered instanceof Boolean)) throw new IllegalArgumentException("boolean rendered flag required");
                    command.rendered=(Boolean)rendered;
                }
                break;
            case "diagnostic": break;
            case "close": break;
            default: throw new IllegalArgumentException("unsupported action");
        }
        return command;
    }
    private static JSONObject read(File file) throws Exception {
        byte[] bytes = new byte[MAX_REQUEST+1];
        int size=0;
        try (FileInputStream input = new FileInputStream(file)) {
            while (size < bytes.length) {
                int count=input.read(bytes,size,bytes.length-size);
                if (count < 0) break;
                size+=count;
            }
        }
        if (size > MAX_REQUEST) throw new IllegalArgumentException("request exceeds 4096 bytes");
        String value;
        try {
            value=StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT).decode(ByteBuffer.wrap(bytes,0,size)).toString();
        } catch (java.nio.charset.CharacterCodingException invalid) {
            throw new IllegalArgumentException("invalid UTF-8 request",invalid);
        }
        return new JSONObject(value);
    }
    private static void publish(File directory, String name, JSONObject value) throws Exception {
        File stage=new File(directory,name+".tmp");
        try (FileOutputStream output=new FileOutputStream(stage)) {
            output.write(value.toString().getBytes(StandardCharsets.UTF_8));
        }
        File target=new File(directory,name);
        // Windows readers or scanners can briefly prevent replacement. Never
        // delete the old reply: readers must continue seeing complete snapshots.
        for (int attempt=0;attempt<10;attempt++) {
            if (stage.renameTo(target)) return;
            if (attempt < 9) Thread.sleep(20);
        }
        throw new IOException("Cannot publish " + name);
    }
    private static JSONObject base() throws Exception {
        return new JSONObject().put("version",1).put("session",SESSION).put("pid",android.os.Process.myPid());
    }
    private static Activity currentActivity() throws Exception {
        // Test-only access to Stone's actual Activity stack; no APK code or
        // supplied class name is invoked. This also works with captures disabled.
        java.lang.reflect.Field field=Class.forName("com.trebledot.stone.runtime.ArtServices").getDeclaredField("activities");
        field.setAccessible(true);
        Object activities=field.get(null);
        java.lang.reflect.Method current=activities.getClass().getDeclaredMethod("currentActivity",Activity.class);
        current.setAccessible(true);
        return (Activity)current.invoke(activities,new Object[]{null});
    }
    private static final class DrawObservation implements ViewTreeObserver.OnDrawListener {
        final View view;
        final String activity, text;
        final long generation=inputGeneration;
        long drawingTime=Long.MIN_VALUE;
        int visits;
        boolean posted, completed;
        DrawObservation(View view, Command command) {
            this.view=view; activity=command.value; text=command.expectedText;
            view.getViewTreeObserver().addOnDrawListener(this);
        }
        void close() {
            ViewTreeObserver observer=view.getViewTreeObserver();
            if (observer.isAlive()) observer.removeOnDrawListener(this);
        }
        public void onDraw() {
            long time=view.getDrawingTime();
            if (posted || time == drawingTime) return;
            drawingTime=time;
            if (++visits < 2) return;
            posted=true;
            new Handler(Looper.getMainLooper()).post(() -> { close(); completed=true; });
        }
    }
    private static boolean rendered(Command command, View decor, JSONObject result) throws Exception {
        if (!command.rendered) return true;
        if (drawObservation == null || drawObservation.view != decor || drawObservation.generation != inputGeneration
                || !drawObservation.activity.equals(command.value) || !java.util.Objects.equals(drawObservation.text,command.expectedText)) {
            if (drawObservation != null) drawObservation.close();
            drawObservation=new DrawObservation(decor,command);
        }
        // Observe natural renderer visits; never force an invalidate or draw.
        result.put("renderVisits",drawObservation.visits).put("renderCompleted",drawObservation.completed);
        return drawObservation.completed;
    }
    private static boolean checkpoint(Command command, JSONObject result) throws Exception {
        Activity activity=currentActivity();
        String observed=activity == null?"":activity.getClass().getName();
        result.put("activity",observed.substring(0,Math.min(observed.length(),256)));
        if (activity == null || !observed.equals(command.value)) return false;
        View decor=activity.getWindow().getDecorView();
        if (decor.getVisibility() != View.VISIBLE || decor.getWidth() <= 0 || decor.getHeight() <= 0) return false;
        if (command.expectedText == null) return rendered(command,decor,result);
        ArrayDeque<View> pending=new ArrayDeque<>();
        pending.add(decor);
        int remaining=8192;
        while (!pending.isEmpty() && remaining-- > 0) {
            View view=pending.removeFirst();
            if (view.getVisibility() != View.VISIBLE) continue;
            if (view.getWidth() > 0 && view.getHeight() > 0 && view instanceof TextView
                    && command.expectedText.contentEquals(((TextView)view).getText())) return rendered(command,decor,result);
            if (view instanceof ViewGroup) {
                ViewGroup group=(ViewGroup)view;
                for (int i=0;i<group.getChildCount();i++) {
                    if (pending.size() >= remaining) return false;
                    pending.addLast(group.getChildAt(i));
                }
            }
        }
        return false;
    }
    private static String bounded(String value) { return value.substring(0,Math.min(256,value.length())); }
    private static boolean diagnostic(File directory) throws Exception {
        Activity activity=currentActivity();
        if (activity == null) throw new IllegalArgumentException("No Activity for failure diagnostics");
        java.lang.reflect.Field field=Class.forName("com.trebledot.stone.runtime.ArtServices").getDeclaredField("windows");
        field.setAccessible(true);
        Object windows=field.get(null);
        java.lang.reflect.Method secure=windows.getClass().getDeclaredMethod("captureSecure",Activity.class);
        secure.setAccessible(true);
        if ((Boolean)secure.invoke(windows,activity)) throw new IllegalArgumentException("capture-protected Activity");
        JSONObject state=base().put("activity",bounded(activity.getClass().getName())).put("uptimeMs",SystemClock.uptimeMillis());
        JSONArray views=new JSONArray();
        ArrayDeque<View> pending=new ArrayDeque<>(); pending.add(activity.getWindow().getDecorView());
        int remaining=8192;
        boolean truncated=false;
        while (!pending.isEmpty() && remaining-- > 0) {
            View view=pending.removeFirst();
            if (view.getVisibility() != View.VISIBLE) continue;
            int[] location=new int[2]; view.getLocationOnScreen(location);
            CharSequence text=view instanceof TextView?((TextView)view).getText():view.getContentDescription();
            views.put(new JSONObject().put("type",bounded(view.getClass().getName())).put("id",view.getId())
                .put("x",location[0]).put("y",location[1]).put("width",view.getWidth()).put("height",view.getHeight())
                .put("clickable",view.isClickable()).put("enabled",view.isEnabled()).put("shown",view.isShown())
                .put("alpha",view.getAlpha()).put("z",view.getZ()).put("text",text == null?JSONObject.NULL:bounded(text.toString()))
                .put("background",view.getBackground() == null?JSONObject.NULL:bounded(view.getBackground().getClass().getName()))
                .put("opacity",view.getBackground() == null?0:view.getBackground().getOpacity()));
            if (view instanceof ViewGroup) {
                ViewGroup group=(ViewGroup)view;
                for (int i=0;i<group.getChildCount();i++) {
                    if (pending.size() >= remaining) { truncated=true; break; }
                    pending.addLast(group.getChildAt(i));
                }
            }
        }
        if (captureProtection() != 0 || (Boolean)secure.invoke(windows,activity))
            throw new IllegalArgumentException("capture protection changed during diagnostics");
        publish(directory,"failure-state.json",state.put("views",views).put("truncated",truncated || !pending.isEmpty())
            .put("renderVisits",drawObservation == null?0:drawObservation.visits));
        return true;
    }
    private static void expectInvalid(JSONObject object, int width, int height) throws Exception {
        boolean rejected=false;
        try { decode(object,width,height); } catch (IllegalArgumentException | org.json.JSONException expected) { rejected=true; }
        if (!rejected) throw new AssertionError("Invalid command accepted");
    }
    private static void verifyProtocol() throws Exception {
        JSONObject valid=base().put("id",1).put("action","tap").put("x",3).put("y",4).put("width",10).put("height",20);
        if (decode(valid,10,20).x != 3) throw new AssertionError("Tap decode");
        expectInvalid(new JSONObject(valid.toString()).put("x",-1),10,20);
        expectInvalid(new JSONObject(valid.toString()).put("x",10),10,20);
        expectInvalid(new JSONObject(valid.toString()).put("x",1.5),10,20);
        expectInvalid(valid,11,20);
        expectInvalid(new JSONObject(valid.toString()).put("session","stale"),10,20);
        expectInvalid(new JSONObject(valid.toString()).put("version",2),10,20);
        expectInvalid(new JSONObject(valid.toString()).put("id",0),10,20);
        expectInvalid(base().put("id",2).put("action","text").put("text","\ud800"),10,20);
        expectInvalid(base().put("id",2).put("action","text").put("text",123),10,20);
        expectInvalid(base().put("id",2).put("action","key").put("key",91),10,20);
        expectInvalid(base().put("id",2).put("action","unknown"),10,20);
        expectInvalid(base().put("id",2).put("action","checkpoint").put("activity",""),10,20);
        expectInvalid(base().put("id",2).put("action","checkpoint").put("activity","sample").put("text",123),10,20);
        expectInvalid(base().put("id",2).put("action","checkpoint").put("activity","sample").put("rendered","true"),10,20);
        System.out.println("PASS APK input protocol bounds, stale viewport/session, version, Unicode and key validation");
    }
    public static int run(AssetManager assets, String unused) throws Exception {
        verifyProtocol();
        // Keep the production code selection, native-library preparation and lifecycle.
        // This endpoint belongs to the isolated test data root, outside APK-owned files.
        File directory=new File("/data/stone-test");
        if (!directory.isDirectory() && !directory.mkdirs()) throw new IOException("Cannot create test endpoint");
        Handler handler=new Handler(Looper.getMainLooper());
        final Throwable[] failure={null};
        final boolean[] requestedClose={false};
        final long deadline=SystemClock.uptimeMillis()+600000;
        Runnable poll=new Runnable() {
            long lastId=0, lastSize=-1;
            int lastProtection=-2;
            @Override public void run() {
                try {
                    if (SystemClock.uptimeMillis() > deadline) throw new IOException("APK interaction timeout");
                    long size=windowSize();
                    int width=(int)(size>>>32),height=(int)size, protection=captureProtection();
                    if (width > 0 && height > 0) {
                        if (size != lastSize || protection != lastProtection) {
                            publish(directory,"input-ready.json",base().put("width",width).put("height",height)
                                .put("captureProtection",protection).put("source","test-window-messages"));
                            lastSize=size; lastProtection=protection;
                        }
                        File request=new File(directory,"input.request"), pending=new File(directory,SESSION+".processing");
                        if (request.isFile() && request.renameTo(pending)) {
                            long id=0;
                            JSONObject result=base();
                            try {
                                JSONObject object=read(pending);
                                Object rawId=object.opt("id");
                                if (rawId instanceof Integer || rawId instanceof Long) id=((Number)rawId).longValue();
                                Command command=decode(object,width,height); id=command.id;
                                if (id <= lastId) throw new IllegalArgumentException("duplicate or out-of-order id");
                                lastId=id;
                                if (protection != 0 && !command.action.equals("close"))
                                    throw new IllegalArgumentException("capture-protected or unavailable window");
                                boolean queued;
                                switch(command.action) {
                                    case "tap": queued=tap(command.x,command.y,width,height); break;
                                    case "text": queued=text(command.value); break;
                                    case "key": queued=key(command.key); break;
                                    case "checkpoint": queued=checkpoint(command,result); break;
                                    case "diagnostic": queued=diagnostic(directory); break;
                                    default: queued=closeWindow(); requestedClose[0]=queued; break;
                                }
                                if (queued && !command.action.equals("checkpoint") && !command.action.equals("diagnostic")) inputGeneration++;
                                String status=command.action.equals("checkpoint")?(queued?"verified":"pending"):(queued?"queued":"rejected");
                                result.put("status",status).put("action",command.action)
                                    .put("uptimeMs",SystemClock.uptimeMillis());
                            } catch (IllegalArgumentException | org.json.JSONException invalid) {
                                String message=String.valueOf(invalid.getMessage());
                                result.put("status","rejected").put("error",message.substring(0,Math.min(message.length(),256)));
                            } finally {
                                if (!pending.delete()) throw new IOException("Cannot retire input request");
                            }
                            publish(directory,"input-result.json",result.put("id",id).put("lastId",lastId));
                        }
                    }
                    if (!requestedClose[0]) handler.postDelayed(this,100);
                } catch (Throwable error) {
                    failure[0]=error; closeWindow();
                }
            }
        };
        handler.post(poll);
        int result;
        try { result=ArtBoot.run("/data/application.apk"); }
        finally { handler.removeCallbacks(poll); if (drawObservation != null) drawObservation.close(); }
        if (result != 0) throw new AssertionError("APK launch failed: " + result);
        if (failure[0] != null) throw new AssertionError("APK test endpoint failed",failure[0]);
        if (!requestedClose[0]) throw new AssertionError("APK window closed before test close command");
        System.out.println("PASS original APK background interaction host exited normally");
        return 42;
    }
}
