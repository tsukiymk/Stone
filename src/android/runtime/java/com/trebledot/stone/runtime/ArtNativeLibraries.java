package com.trebledot.stone.runtime;

import android.content.pm.ApplicationInfo;
import android.os.Build;
import java.io.*;
import java.util.*;
import java.util.zip.*;

/** Prepares the selected APK's libraries before constructing its class loader. */
final class ArtNativeLibraries {
    private ArtNativeLibraries() {}
    private static final boolean DIAGNOSTICS = Boolean.getBoolean("stone.diagnostics");
    private static void timing(String phase, long start, String detail) {
        if (DIAGNOSTICS) System.err.println("[stone-native] " + phase + " ms=" +
            ((System.nanoTime() - start) / 1_000_000) + " " + detail);
    }

    static void prepare(ApplicationInfo info) throws IOException {
        String abi = ArtPackageCompatibility.imageAbi(Build.SUPPORTED_64_BIT_ABIS);
        long total = System.nanoTime(), phase = total;
        if (DIAGNOSTICS) System.err.println("[stone-native] apk-digest begin bytes=" + new File(info.sourceDir).length());
        String identity = digest(new File(info.sourceDir));
        timing("apk-digest", phase, "abi=" + abi);
        boolean hasLibraries;
        File directory;
        try (ZipFile zip = new ZipFile(info.sourceDir)) {
            abi = ArtPackageCompatibility.nativeAbi(zip, abi);
            List<ZipEntry> entries = ArtPackageCompatibility.nativeLibraries(zip, abi);
            directory = new File(info.dataDir, "code_cache/stone-native/" + identity + "/" + abi);
            if (!directory.isDirectory() && !directory.mkdirs()) throw new IOException("Cannot prepare APK native libraries");
            hasLibraries = !entries.isEmpty();
            for (ZipEntry entry : entries) {
                String path = entry.getName();
                String name = path.substring(path.lastIndexOf('/') + 1);
                long size = entry.getSize();
                long entryStart = System.nanoTime();
                if (DIAGNOSTICS) System.err.println("[stone-native] entry begin name=" + name + " bytes=" + size);
                File target = new File(directory, name);
                // Verify warm files too; a writable or stale copy must never be loaded.
                String expected;
                phase = System.nanoTime();
                try (InputStream input = zip.getInputStream(entry)) { expected = digest(input); }
                timing("archive-digest", phase, "name=" + name);
                if (target.isFile() && !target.canWrite()) {
                    phase = System.nanoTime();
                    boolean matches = expected.equals(digest(target));
                    timing("cached-digest", phase, "name=" + name + " matches=" + matches);
                    if (matches) { timing("entry-ready", entryStart, "name=" + name + " reused=true"); continue; }
                }
                File temporary = File.createTempFile("native-", ".tmp", directory);
                try {
                    phase = System.nanoTime();
                    try (InputStream input = zip.getInputStream(entry); OutputStream output = new FileOutputStream(temporary)) {
                        byte[] buffer = new byte[65536];
                        long written = 0;
                        for (int count; (count = input.read(buffer)) != -1;) {
                            if ((written += count) > size) throw new IOException("Invalid APK native library size");
                            output.write(buffer, 0, count);
                        }
                        if (written != size) throw new IOException("Truncated APK native library");
                    }
                    timing("extract", phase, "name=" + name);
                    phase = System.nanoTime();
                    if (!expected.equals(digest(temporary)) || !temporary.setReadOnly())
                        throw new IOException("Cannot seal APK native library");
                    timing("verify-extracted", phase, "name=" + name);
                    if (target.exists() && (!target.setWritable(true) || !target.delete())) throw new IOException("Cannot replace APK native library");
                    if (!temporary.renameTo(target)) throw new IOException("Cannot publish APK native library");
                    timing("entry-ready", entryStart, "name=" + name + " reused=false");
                } finally { temporary.delete(); }
            }
        }
        info.nativeLibraryDir = hasLibraries ? directory.getPath() : null;
        timing("prepare-complete", total, "abi=" + abi);
    }

    private static String digest(File file) throws IOException {
        try (InputStream input = new FileInputStream(file)) { return digest(input); }
    }

    static String prepareImageProvider(ApplicationInfo info,String data,String library) throws IOException {
        ApplicationInfo extraction=new ApplicationInfo(info); extraction.dataDir=data;
        prepare(extraction);
        if(extraction.nativeLibraryDir!=null) return extraction.nativeLibraryDir;
        File source=imageLibrary(info,library);
        if(source==null) throw new IOException("Image provider native library is absent");
        String expected=digest(source);
        File directory=new File(data,"code_cache/stone-webview/"+digest(new File(info.sourceDir))+"-"+expected);
        if(!directory.isDirectory() && !directory.mkdirs()) throw new IOException("Cannot prepare WebView native cache");
        File target=new File(directory,library);
        if(!target.isFile() || target.canWrite() || !expected.equals(digest(target))) {
            File temporary=File.createTempFile("webview-",".tmp",directory);
            try {
                try(InputStream input=new FileInputStream(source); OutputStream output=new FileOutputStream(temporary)) {
                    byte[] buffer=new byte[65536]; long total=0;
                    for(int count;(count=input.read(buffer))!=-1;) {
                        if((total+=count)>256L*1024*1024) throw new IOException("WebView native library exceeds size limit");
                        output.write(buffer,0,count);
                    }
                }
                if(!expected.equals(digest(temporary)) || !temporary.setReadOnly()) throw new IOException("Cannot seal WebView native library");
                if(target.exists() && (!target.setWritable(true) || !target.delete())) throw new IOException("Cannot replace WebView native cache");
                if(!temporary.renameTo(target)) throw new IOException("Cannot publish WebView native library");
            } finally { temporary.delete(); }
        }
        return directory.getPath();
    }

    static File imageLibrary(ApplicationInfo info,String library) throws IOException {
        String isa="x86_64".equals(Build.SUPPORTED_64_BIT_ABIS[0])?"x86_64":"arm64";
        File parent=new File(info.sourceDir).getCanonicalFile().getParentFile();
        File file=new File(parent,"lib/"+isa+"/"+library).getCanonicalFile();
        return file.getPath().startsWith(parent.getPath()+"/") && file.isFile()?file:null;
    }
    private static String digest(InputStream input) throws IOException {
        return nativeDigest(input);
    }
    private static native String nativeDigest(InputStream input) throws IOException;
}
