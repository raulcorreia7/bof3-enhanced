package org.bof3.port;

import java.io.File;
import java.io.IOException;

/** Thin JNI bridge to the C++23 disc import and verification core. */
final class NativeDisc {
    static final int MAX_SCAN_DEPTH = 3;

    static {
        System.loadLibrary("c++_shared");
        System.loadLibrary("SDL3");
        System.loadLibrary("bof3-enhanced");
    }

    interface Progress {
        void onProgress(int trackIndex, int trackCount, String trackName,
                        long bytesDone, long totalBytes);
        boolean isCancelled();
    }

    static final class Status {
        final boolean installed;
        final boolean redumpExact;
        final int presentTracks;
        final int totalTracks;
        final int saveCount;
        final long installedBytes;
        final long expectedBytes;
        final int modCount;
        final String formatLabel;
        final String primaryName;
        final String summary;

        Status(boolean installed, boolean redumpExact, int presentTracks, int totalTracks,
               int saveCount, long installedBytes, long expectedBytes, int modCount,
               String formatLabel, String primaryName, String summary) {
            this.installed = installed;
            this.redumpExact = redumpExact;
            this.presentTracks = presentTracks;
            this.totalTracks = totalTracks;
            this.saveCount = saveCount;
            this.installedBytes = installedBytes;
            this.expectedBytes = expectedBytes;
            this.modCount = modCount;
            this.formatLabel = formatLabel;
            this.primaryName = primaryName;
            this.summary = summary;
        }
    }

    private NativeDisc() {}

    static Status inspect(File filesDir) { return nativeInspect(filesDir.getAbsolutePath()); }
    static String primaryPath(File filesDir) { return nativePrimaryPath(filesDir.getAbsolutePath()); }
    static Status verify(File filesDir, Progress cb) throws IOException {
        return nativeVerify(filesDir.getAbsolutePath(), cb);
    }
    static Status importFds(File filesDir, String[] names, String[] parentIds, int[] depths,
                            int[] fds, Progress cb) throws IOException {
        return nativeImportFds(filesDir.getAbsolutePath(), names, parentIds, depths, fds, cb);
    }
    static void clear(File filesDir) throws IOException { nativeClear(filesDir.getAbsolutePath()); }
    static String sanitizeRenderer(String mode) { return nativeSanitizeRenderer(mode); }
    static String defaultRenderer(boolean hasVulkan) { return nativeDefaultRenderer(hasVulkan); }
    static boolean isCandidate(String name) { return name != null && nativeIsCandidate(name); }
    static String formatSize(long bytes) { return nativeFormatSize(bytes); }

    private static native Status nativeInspect(String filesDir);
    private static native String nativePrimaryPath(String filesDir);
    private static native Status nativeVerify(String filesDir, Progress cb) throws IOException;
    private static native Status nativeImportFds(String filesDir, String[] names, String[] parentIds,
                                                  int[] depths, int[] fds, Progress cb) throws IOException;
    private static native void nativeClear(String filesDir) throws IOException;
    private static native String nativeSanitizeRenderer(String mode);
    private static native String nativeDefaultRenderer(boolean hasVulkan);
    private static native boolean nativeIsCandidate(String name);
    private static native String nativeFormatSize(long bytes);
}
