package com.trebledot.stone.probe;

import android.content.Context;
import android.content.res.AssetManager;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.Looper;
import android.view.Surface;
import com.trebledot.stone.runtime.ArtApplication;
import com.trebledot.stone.runtime.ArtPackage;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Collections;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;
import java.util.function.BooleanSupplier;

/** Runs the selected image's MediaPlayer against the generated two-second H.264/AAC MP4. */
public final class MediaPlayerProbe {
    private static final int WIDTH = 160, HEIGHT = 96;

    private static void check(boolean ok, String message) {
        if (!ok) throw new AssertionError(message);
    }

    private static void until(BooleanSupplier ready, String message) throws Exception {
        long deadline = System.nanoTime() + 10_000_000_000L;
        while (!ready.getAsBoolean() && System.nanoTime() < deadline) {
            BroadcastProbe.drain();
            Thread.sleep(5);
        }
        check(ready.getAsBoolean(), message);
    }

    private static void onMain() {
        check(Looper.myLooper() == Looper.getMainLooper(), "MediaPlayer listener ran outside its creation Looper");
    }

    private static void playFile(byte[] media) throws Exception {
        // Place the presentation inside a larger file. The player must retain the supplied fd range after close.
        File source = new File("/data/player-slice.bin");
        byte[] padding = new byte[127];
        try (FileOutputStream out = new FileOutputStream(source)) {
            out.write(padding);
            out.write(media);
            out.write(padding);
        }
        Constructor<Surface> constructor = Surface.class.getDeclaredConstructor();
        constructor.setAccessible(true);
        Surface surface = constructor.newInstance();
        Class<?> views = Class.forName("com.trebledot.stone.runtime.ArtSurfaceViews");
        Method create = views.getDeclaredMethod("createNative", Surface.class, int.class, int.class);
        Method pixels = views.getDeclaredMethod("pixelsNative", long.class);
        create.setAccessible(true);
        pixels.setAccessible(true);
        long token = (Long)create.invoke(null, surface, WIDTH, HEIGHT);
        check(token != 0 && surface.isValid(), "Could not create software Surface");
        MediaPlayer player = new MediaPlayer();
        int[] prepared = {0}, completed = {0};
        boolean[] sizeChanged = {false};
        player.setOnPreparedListener(p -> { onMain(); prepared[0]++; });
        player.setOnCompletionListener(p -> { onMain(); completed[0]++; });
        player.setOnVideoSizeChangedListener((p, width, height) -> {
            onMain();
            if (width == WIDTH && height == HEIGHT) sizeChanged[0] = true;
        });
        player.setOnErrorListener((p, what, extra) -> {
            throw new AssertionError("Valid fd playback failed: " + what + "/" + extra);
        });
        try {
            player.setSurface(surface);
            try (FileInputStream in = new FileInputStream(source)) {
                player.setDataSource(in.getFD(), padding.length, media.length);
            }
            player.prepareAsync();
            until(() -> prepared[0] > 0, "No asynchronous prepared callback");
            int duration = player.getDuration();
            check(duration >= 1950 && duration <= 2150, "Unexpected MP4 duration " + duration);
            check(player.getVideoWidth() == WIDTH && player.getVideoHeight() == HEIGHT, "Wrong MP4 video geometry");
            boolean audioTrack = false, videoTrack = false;
            for (MediaPlayer.TrackInfo track : player.getTrackInfo()) {
                audioTrack |= track.getTrackType() == MediaPlayer.TrackInfo.MEDIA_TRACK_TYPE_AUDIO;
                videoTrack |= track.getTrackType() == MediaPlayer.TrackInfo.MEDIA_TRACK_TYPE_VIDEO;
            }
            check(audioTrack && videoTrack, "MP4 metadata did not expose both encoded tracks");
            player.start();
            boolean red = false, blue = false, progressed = false;
            long end = System.nanoTime() + 10_000_000_000L;
            while (completed[0] == 0 && System.nanoTime() < end) {
                BroadcastProbe.drain();
                int[] frame = (int[])pixels.invoke(null, token);
                if (frame != null) {
                    check(frame.length == WIDTH * HEIGHT, "Wrong software Surface frame size");
                    int center = frame[WIDTH * (HEIGHT / 2) + WIDTH / 2];
                    int r = center >>> 16 & 255, g = center >>> 8 & 255, b = center & 255;
                    if (r > 200 && b < 50 && g < 50) red = true;
                    if (red && b > 200 && r < 50 && g < 50) blue = true;
                }
                int position = player.getCurrentPosition();
                if (player.isPlaying() && position > 50 && position < duration - 50) progressed = true;
                Thread.sleep(5);
            }
            check(prepared[0] == 1 && completed[0] == 1 && sizeChanged[0], "Missing or duplicate MediaPlayer event");
            check(progressed && !player.isPlaying() && Math.abs(duration - player.getCurrentPosition()) < 150,
                    "Playback did not advance to the end");
            check(red && blue, "Surface did not display red followed by blue: red=" + red + " blue=" + blue);
            System.out.println("PASS MediaPlayer fd slice: prepared, progress, 160x96 red then blue, completion at "
                    + player.getCurrentPosition() + "/" + duration + " ms");
        } finally {
            player.release();
            player.release();
            try {
                check(surface.isValid(), "MediaPlayer released the caller's Surface");
            } finally { surface.release(); }
        }
        try {
            player.getCurrentPosition();
            throw new AssertionError("Position after release did not fail");
        } catch (IllegalStateException expected) { }
    }

    private static void errors(byte[] media) throws Exception {
        MediaPlayer player = new MediaPlayer();
        int[] errors = {0}, completions = {0};
        player.setOnErrorListener((p, what, extra) -> { onMain(); errors[0]++; return true; });
        player.setOnCompletionListener(p -> completions[0]++);
        try {
            try (FileInputStream in = new FileInputStream("/data/player-slice.bin")) {
                // This nonmedia prefix precedes a valid MP4. A reader leaking past length would see that MP4.
                player.setDataSource(in.getFD(), 0, 127);
            }
            player.prepareAsync();
            until(() -> errors[0] != 0, "Unsupported stream produced no async error");
            check(errors[0] == 1 && completions[0] == 0, "Handled media error triggered completion");
            player.reset();
            try (FileInputStream in = new FileInputStream("/data/player-fixture.mp4")) {
                player.setDataSource(in.getFD(), 0, media.length);
            }
            player.prepare();
            check(player.getVideoWidth() == WIDTH, "Player failed to recover after reset");
        } finally { player.release(); }
    }

    private static void serve(Socket socket, byte[] media, AtomicBoolean headerSeen) throws Exception {
        socket.setSoTimeout(3000);
        BufferedReader input = new BufferedReader(new InputStreamReader(socket.getInputStream(), StandardCharsets.US_ASCII));
        String request = input.readLine();
        if (request == null) return;
        check(request.startsWith("GET /fixture.mp4 ") || request.startsWith("HEAD /fixture.mp4 "), request);
        int first = 0, last = media.length - 1;
        boolean partial = false, header = false;
        for (String line = input.readLine(); line != null && !line.isEmpty(); line = input.readLine()) {
            header |= line.equalsIgnoreCase("X-Stone-Player: fixture");
            if (line.toLowerCase(Locale.ROOT).startsWith("range: bytes=")) {
                String[] range = line.substring(13).trim().split("-", -1);
                first = Integer.parseInt(range[0]);
                if (!range[1].isEmpty()) last = Math.min(last, Integer.parseInt(range[1]));
                partial = true;
            }
        }
        if (header) headerSeen.set(true);
        OutputStream out = socket.getOutputStream();
        if (first < 0 || first > last) {
            out.write(("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + media.length
                    + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
            return;
        }
        String status = partial ? "206 Partial Content" : "200 OK";
        String range = partial ? "Content-Range: bytes " + first + "-" + last + "/" + media.length + "\r\n" : "";
        out.write(("HTTP/1.1 " + status + "\r\nContent-Type: video/mp4\r\nAccept-Ranges: bytes\r\n" + range
                + "Content-Length: " + (last-first+1) + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
        if (request.startsWith("GET ")) out.write(media, first, last-first+1);
    }

    private static void http(Context context, byte[] media) throws Exception {
        AtomicBoolean header = new AtomicBoolean();
        AtomicReference<Throwable> failure = new AtomicReference<>();
        try (ServerSocket origin = new ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))) {
            Thread server = new Thread(() -> {
                try {
                    while (!origin.isClosed())
                        try (Socket socket = origin.accept()) { serve(socket, media, header); }
                } catch (Throwable error) { if (!origin.isClosed()) failure.set(error); }
            }, "Stone local MP4 origin");
            server.setDaemon(true);
            server.start();
            MediaPlayer player = new MediaPlayer();
            try {
                player.setDataSource(context, Uri.parse("http://127.0.0.1:" + origin.getLocalPort() + "/fixture.mp4"),
                        Collections.singletonMap("X-Stone-Player", "fixture"));
                player.prepare();
                check(header.get() && player.getVideoHeight() == HEIGHT, "HTTP header or playback metadata missing");
                boolean[] sought = {false};
                player.setOnSeekCompleteListener(p -> { onMain(); sought[0] = true; });
                player.seekTo(1000L, MediaPlayer.SEEK_CLOSEST);
                until(() -> sought[0], "Missing seek-complete callback");
                check(Math.abs(1000 - player.getCurrentPosition()) <= 100, "HTTP seek did not reach one second");
                player.start();
                until(() -> player.getCurrentPosition() > 1100, "HTTP playback did not advance");
                player.pause();
                int position = player.getCurrentPosition();
                Thread.sleep(100);
                check(!player.isPlaying() && player.getCurrentPosition() == position, "Pause continued playback");
                player.stop();
            } finally {
                player.release();
                origin.close();
                server.join(4000);
            }
            check(!server.isAlive(), "Local MP4 origin did not close");
            if (failure.get() != null) throw new AssertionError("Local MP4 response failed", failure.get());
        }
        System.out.println("PASS MediaPlayer loopback HTTP with headers, synchronous prepare, seek, pause and stop");
    }

    public static int run(AssetManager assets, String unused) throws Exception {
        ArtApplication app = ArtApplication.start(ArtPackage.openApplication(assets, "/data/application.apk"));
        StartupServicesProbe.audioPlayerEvents();
        byte[] media = Files.readAllBytes(Paths.get("/data/player-fixture.mp4"));
        if("1".equals(System.getenv("STONE_ART_TEXTURE_VIEWS"))) {
            GlSurfaceProbe.textureView(app,null);
            GlSurfaceProbe.textureView(app,media);
            GlSurfaceProbe.textureView(app,new byte[0]);
        }
        playFile(media);
        errors(media);
        http(app.context, media);
        return 42;
    }
}
