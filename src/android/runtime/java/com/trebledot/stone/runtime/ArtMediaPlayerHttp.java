package com.trebledot.stone.runtime;

import android.app.Application;
import android.content.pm.PackageManager;
import android.security.NetworkSecurityPolicy;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Seekable HTTP media bytes fetched through the application's Android network stack. */
final class ArtMediaPlayerHttp {
    private static final Pattern RANGE = Pattern.compile("bytes ([0-9]+)-([0-9]+)/([0-9]+)");
    private final URL source;
    private final String[] keys;
    private final String[] values;
    private boolean allowDomainRedirect = true;
    private boolean allowProtocolRedirect = true;
    private HttpURLConnection connection;
    private InputStream input;
    private long position;
    private long responseEnd;
    private long length = -1;
    private String etag;

    ArtMediaPlayerHttp(String url, String[] keys, String[] values) throws Exception {
        Application app = (Application) Class.forName("android.app.ActivityThread")
                .getMethod("currentApplication").invoke(null);
        if (app == null || app.checkSelfPermission(android.Manifest.permission.INTERNET)
                != PackageManager.PERMISSION_GRANTED)
            throw new SecurityException("MediaPlayer HTTP requires INTERNET");
        source = new URL(url);
        checkUrl(source);
        this.keys = keys == null ? new String[0] : keys.clone();
        this.values = values == null ? new String[0] : values.clone();
        if (this.keys.length != this.values.length)
            throw new IllegalArgumentException("Mismatched media HTTP headers");
        for (int i = 0; i < this.keys.length; ++i) {
            String key = this.keys[i], value = this.values[i];
            if (key == null || !key.matches("[!#$%&'*+.^_`|~0-9a-zA-Z-]+") || value == null
                    || value.indexOf('\r') >= 0 || value.indexOf('\n') >= 0 || value.indexOf('\0') >= 0)
                throw new IllegalArgumentException("Invalid media HTTP header");
            if ("android-allow-cross-domain-redirect".equalsIgnoreCase(key)) {
                try {
                    allowDomainRedirect = Long.parseLong(value) != 0;
                } catch (NumberFormatException e) {
                    allowDomainRedirect = "true".equalsIgnoreCase(value) || "yes".equalsIgnoreCase(value);
                }
                allowProtocolRedirect = allowDomainRedirect;
            }
        }
    }

    private static void checkUrl(URL url) throws IOException {
        String protocol = url.getProtocol();
        if (!("http".equals(protocol) || "https".equals(protocol)) || url.getHost().isEmpty()
                || url.getUserInfo() != null)
            throw new IOException("Unsupported media URL");
        if ("http".equals(protocol) && !NetworkSecurityPolicy.getInstance().isCleartextTrafficPermitted(url.getHost()))
            throw new IOException("Cleartext media traffic is disabled for the host");
    }

    private static boolean sameOrigin(URL a, URL b) {
        return a.getProtocol().equals(b.getProtocol()) && a.getHost().equalsIgnoreCase(b.getHost())
                && (a.getPort() < 0 ? a.getDefaultPort() : a.getPort())
                   == (b.getPort() < 0 ? b.getDefaultPort() : b.getPort());
    }

    private void open(long offset) throws IOException {
        close();
        URL current = source;
        for (int redirects = 0; redirects <= 10; ++redirects) {
            checkUrl(current);
            HttpURLConnection next = (HttpURLConnection) current.openConnection();
            try {
                next.setConnectTimeout(10000);
                next.setReadTimeout(10000);
                next.setInstanceFollowRedirects(false);
                if (sameOrigin(source, current)) {
                    for (int i = 0; i < keys.length; ++i) {
                        String key = keys[i];
                        if (!"android-allow-cross-domain-redirect".equalsIgnoreCase(key)
                                && !"Range".equalsIgnoreCase(key) && !"Accept-Encoding".equalsIgnoreCase(key)
                                && !"Host".equalsIgnoreCase(key))
                            next.setRequestProperty(key, values[i]);
                    }
                }
                next.setRequestProperty("Accept-Encoding", "identity");
                next.setRequestProperty("Range", "bytes=" + offset + "-");
                int status = next.getResponseCode();
                if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
                    String target = next.getHeaderField("Location");
                    if (target == null) throw new IOException("Missing media redirect location");
                    URL redirected = new URL(current, target);
                    if ((!allowDomainRedirect && !current.getHost().equalsIgnoreCase(redirected.getHost()))
                            || (!allowProtocolRedirect && !current.getProtocol().equals(redirected.getProtocol())))
                        throw new IOException("Media redirect disallowed");
                    current = redirected;
                    continue;
                }
                long bytes, limit;
                if (status == HttpURLConnection.HTTP_PARTIAL) {
                    String range = next.getHeaderField("Content-Range");
                    Matcher parsed = RANGE.matcher(range == null ? "" : range);
                    if (!parsed.matches() || Long.parseLong(parsed.group(1)) != offset)
                        throw new IOException("Invalid media byte range");
                    bytes = Long.parseLong(parsed.group(3));
                    long end = Long.parseLong(parsed.group(2));
                    if (end < offset || end >= bytes)
                        throw new IOException("Invalid media range bounds");
                    limit = end + 1;
                } else if (status == HttpURLConnection.HTTP_OK && offset == 0) {
                    bytes = next.getContentLengthLong();
                    limit = bytes;
                } else {
                    throw new IOException("Media server did not provide the requested bytes");
                }
                String tag = next.getHeaderField("ETag");
                if (bytes <= 0 || (length >= 0 && length != bytes) || (etag != null && !etag.equals(tag)))
                    throw new IOException("Unknown or changed media representation");
                input = next.getInputStream();
                connection = next;
                length = bytes;
                position = offset;
                responseEnd = limit;
                etag = tag;
                return;
            } finally {
                if (next != connection) next.disconnect();
            }
        }
        throw new IOException("Too many media redirects");
    }

    synchronized long size() throws IOException {
        if (length < 0) open(0);
        return length;
    }

    synchronized int readAt(long offset, byte[] data) throws IOException {
        if (offset < 0 || offset > size()) throw new IOException("Invalid media offset");
        if (offset == length || data.length == 0) return 0;
        if (input == null || position != offset || offset == responseEnd) open(offset);
        int count = input.read(data, 0, (int) Math.min(data.length, responseEnd - offset));
        if (count <= 0) throw new IOException("Unexpected end of media response");
        position += count;
        return count;
    }

    synchronized void close() {
        if (input != null) {
            try { input.close(); } catch (IOException ignored) { }
            input = null;
        }
        if (connection != null) {
            connection.disconnect();
            connection = null;
        }
    }
}
