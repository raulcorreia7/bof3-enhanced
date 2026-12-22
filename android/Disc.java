package org.bof3.port;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

final class Disc {
    static final class Track {
        final String name;
        final int size;
        final byte[] hash;

        Track(String name, int size, String sha1) {
            this.name = name;
            this.size = size;
            this.hash = new byte[20];
            for (int i = 0; i < hash.length; i++) {
                hash[i] = (byte) Integer.parseInt(sha1.substring(2 * i, 2 * i + 2), 16);
            }
        }
    }

    interface Source {
        InputStream open(String name) throws IOException;
    }

    interface Progress {
        void onProgress(int trackIndex, int trackCount, String trackName,
                        long bytesDone, long totalBytes);

        default boolean isCancelled() {
            return false;
        }
    }

    static final class Status {
        final boolean installed;
        final int presentTracks;
        final int totalTracks;
        final long installedBytes;
        final long expectedBytes;
        final String summary;

        Status(boolean installed, int presentTracks, int totalTracks,
               long installedBytes, long expectedBytes, String summary) {
            this.installed = installed;
            this.presentTracks = presentTracks;
            this.totalTracks = totalTracks;
            this.installedBytes = installedBytes;
            this.expectedBytes = expectedBytes;
            this.summary = summary;
        }
    }

    static final class TreeEntry {
        final String name;
        final String documentId;
        final boolean isDirectory;

        TreeEntry(String name, String documentId, boolean isDirectory) {
            this.name = name;
            this.documentId = documentId;
            this.isDirectory = isDirectory;
        }
    }

    interface SubdirLister {
        List<TreeEntry> list(String directoryId) throws IOException;
    }

    private static final String DISC_DIR = "disc";
    private static final String STAGING_DIR = "disc-import";
    private static final String BACKUP_DIR = "disc-backup";
    private static final long PROGRESS_STEP_BYTES = 512L * 1024L;

    static File cue(File files) {
        return new File(new File(files, DISC_DIR), DiscIndex.TRACKS[0].name);
    }

    static long totalBytes() {
        long total = 0L;
        for (Track track : DiscIndex.TRACKS) {
            total += Integer.toUnsignedLong(track.size);
        }
        return total;
    }

    static Status inspect(File files) {
        File dir = new File(files, DISC_DIR);
        int totalTracks = DiscIndex.TRACKS.length;
        long expected = totalBytes();
        if (!dir.isDirectory()) {
            return new Status(false, 0, totalTracks, 0L, expected,
                "No disc image installed yet.");
        }
        int present = 0;
        int exact = 0;
        long installed = 0L;
        for (Track track : DiscIndex.TRACKS) {
            File file = new File(dir, track.name);
            if (!file.isFile()) {
                continue;
            }
            present++;
            long len = file.length();
            installed += len;
            if (len == Integer.toUnsignedLong(track.size)) {
                exact++;
            }
        }
        if (exact == totalTracks) {
            return new Status(true, present, totalTracks, installed, expected,
                totalTracks + "/" + totalTracks + " tracks ready (" + formatMb(installed) + ")");
        }
        if (present == 0) {
            return new Status(false, 0, totalTracks, 0L, expected,
                "No disc image installed yet.");
        }
        return new Status(false, present, totalTracks, installed, expected,
            "Incomplete or damaged disc (" + exact + "/" + totalTracks + " tracks match size).");
    }

    static void install(File files, Source source) throws IOException {
        install(files, source, null);
    }

    // Only the pinned filenames become local paths. Never follow paths supplied by a CUE.
    static void install(File files, Source source, Progress progress) throws IOException {
        File staging = new File(files, STAGING_DIR);
        File target = new File(files, DISC_DIR);
        File backup = new File(files, BACKUP_DIR);
        deleteTree(staging);
        if (!staging.mkdir() && !staging.isDirectory()) {
            throw new IOException("Cannot create the import folder.");
        }
        long expectedTotal = totalBytes();
        long completedBeforeTrack = 0L;
        boolean swapped = false;
        boolean backedUp = false;
        try {
            int trackCount = DiscIndex.TRACKS.length;
            for (int i = 0; i < trackCount; i++) {
                checkCancelled(progress);
                Track track = DiscIndex.TRACKS[i];
                try (InputStream input = source.open(track.name)) {
                    if (input == null) {
                        throw new IOException("Missing " + track.name);
                    }
                    copyAndVerify(track, input, new File(staging, track.name),
                        i + 1, trackCount, completedBeforeTrack, expectedTotal, progress);
                }
                completedBeforeTrack += Integer.toUnsignedLong(track.size);
            }
            checkCancelled(progress);
            deleteTree(backup);
            if (target.exists()) {
                if (!target.renameTo(backup)) {
                    throw new IOException("Cannot replace the existing disc folder.");
                }
                backedUp = true;
            }
            if (!staging.renameTo(target)) {
                if (backedUp && !backup.renameTo(target)) {
                    throw new IOException("Cannot finish the import or restore the previous disc.");
                }
                throw new IOException("Cannot finish the import.");
            }
            swapped = true;
            deleteTree(backup);
        } finally {
            if (!swapped) {
                deleteTree(staging);
                if (backedUp && !target.exists()) {
                    backup.renameTo(target);
                }
            }
        }
    }

    static void verifyInstalled(File files, Progress progress) throws IOException {
        File dir = new File(files, DISC_DIR);
        if (!dir.isDirectory()) {
            throw new IOException("No disc image is installed.");
        }
        long expectedTotal = totalBytes();
        long completedBeforeTrack = 0L;
        int trackCount = DiscIndex.TRACKS.length;
        for (int i = 0; i < trackCount; i++) {
            checkCancelled(progress);
            Track track = DiscIndex.TRACKS[i];
            File file = new File(dir, track.name);
            if (!file.isFile()) {
                throw new IOException("Missing " + track.name);
            }
            try (InputStream input = new FileInputStream(file)) {
                verifyStream(track, input, null, i + 1, trackCount,
                    completedBeforeTrack, expectedTotal, progress);
            }
            completedBeforeTrack += Integer.toUnsignedLong(track.size);
        }
    }

    static Map<String, String> resolveTreeDirectory(List<TreeEntry> rootEntries,
                                                    SubdirLister subdirLister) throws IOException {
        Map<String, String> rootMap = matchTrackEntries(rootEntries);
        int expected = DiscIndex.TRACKS.length;
        if (rootMap.size() == expected) {
            return rootMap;
        }
        Map<String, String> best = rootMap;
        if (subdirLister != null) {
            for (TreeEntry entry : rootEntries) {
                if (!entry.isDirectory || entry.documentId == null) {
                    continue;
                }
                List<TreeEntry> children = subdirLister.list(entry.documentId);
                Map<String, String> subMap = matchTrackEntries(children);
                if (subMap.size() == expected) {
                    return subMap;
                }
                if (subMap.size() > best.size()) {
                    best = subMap;
                }
            }
        }
        return best;
    }

    private static Map<String, String> matchTrackEntries(List<TreeEntry> entries)
            throws IOException {
        Map<String, String> exact = new HashMap<>();
        Map<String, String> lower = new HashMap<>();
        if (entries != null) {
            for (TreeEntry entry : entries) {
                if (entry == null || entry.isDirectory || entry.name == null
                    || entry.documentId == null) {
                    continue;
                }
                for (Track track : DiscIndex.TRACKS) {
                    if (track.name.equals(entry.name)) {
                        if (exact.put(track.name, entry.documentId) != null) {
                            throw new IOException("Duplicate file " + track.name);
                        }
                    } else if (track.name.equalsIgnoreCase(entry.name)) {
                        lower.putIfAbsent(track.name, entry.documentId);
                    }
                }
            }
        }
        Map<String, String> resolved = new HashMap<>(lower);
        resolved.putAll(exact);
        return resolved;
    }

    static String sanitizeRendererMode(String raw) {
        if (raw == null) {
            return "auto";
        }
        String norm = raw.trim().toLowerCase(Locale.ROOT);
        if ("vulkan".equals(norm)) {
            return "vulkan";
        }
        if ("opengles".equals(norm) || "gles".equals(norm) || "opengl".equals(norm)) {
            return "opengles";
        }
        if ("software".equals(norm)) {
            return "software";
        }
        return "auto";
    }

    static String formatGlEsVersion(int reqGlEsVersion) {
        if (reqGlEsVersion <= 0) {
            return "Unavailable";
        }
        int major = (reqGlEsVersion >>> 16) & 0xFFFF;
        int minor = reqGlEsVersion & 0xFFFF;
        return "OpenGL ES " + major + "." + minor;
    }

    static String formatVulkanVersion(boolean has13, boolean has12, boolean has11,
                                      boolean has10, boolean hasLevel) {
        if (has13) {
            return "Vulkan 1.3";
        }
        if (has12) {
            return "Vulkan 1.2";
        }
        if (has11) {
            return "Vulkan 1.1";
        }
        if (has10) {
            return "Vulkan 1.0";
        }
        return hasLevel ? "Vulkan" : null;
    }

    static String formatMb(long bytes) {
        if (bytes < 1024L * 1024L) {
            return Math.max(0L, bytes) + " B";
        }
        long mb = Math.round(bytes / (1024.0 * 1024.0));
        return mb + " MB";
    }

    private static void copyAndVerify(Track track, InputStream input, File file,
                                      int trackIndex, int trackCount,
                                      long baseDone, long totalBytes,
                                      Progress progress) throws IOException {
        try (FileOutputStream output = new FileOutputStream(file)) {
            verifyStream(track, input, output, trackIndex, trackCount,
                baseDone, totalBytes, progress);
            output.getFD().sync();
        }
    }

    private static void verifyStream(Track track, InputStream input, FileOutputStream output,
                                     int trackIndex, int trackCount,
                                     long baseDone, long totalBytes,
                                     Progress progress) throws IOException {
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-1");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        byte[] buffer = new byte[128 * 1024];
        long expected = Integer.toUnsignedLong(track.size);
        long readTotal = 0L;
        long nextReport = 0L;
        report(progress, trackIndex, trackCount, track.name, baseDone, totalBytes);
        while (readTotal < expected) {
            checkCancelled(progress);
            int want = (int) Math.min(expected - readTotal, buffer.length);
            int count = input.read(buffer, 0, want);
            if (count <= 0) {
                break;
            }
            digest.update(buffer, 0, count);
            if (output != null) {
                output.write(buffer, 0, count);
            }
            readTotal += count;
            if (progress != null && (readTotal >= nextReport || readTotal == expected)) {
                report(progress, trackIndex, trackCount, track.name,
                    baseDone + readTotal, totalBytes);
                nextReport = readTotal + PROGRESS_STEP_BYTES;
            }
        }
        if (readTotal != expected) {
            throw new IOException("Wrong size for " + track.name
                + " (expected " + expected + " bytes, got " + readTotal + " bytes).");
        }
        if (input.read() != -1) {
            throw new IOException("Wrong size for " + track.name
                + " (file is larger than expected " + expected + " bytes).");
        }
        if (!Arrays.equals(digest.digest(), track.hash)) {
            throw new IOException("Checksum mismatch for " + track.name
                + ". Please select the Redump US disc image.");
        }
    }

    private static void report(Progress progress, int trackIndex, int trackCount,
                               String trackName, long done, long total) {
        if (progress != null) {
            progress.onProgress(trackIndex, trackCount, trackName, done, total);
        }
    }

    private static void checkCancelled(Progress progress) throws IOException {
        if (Thread.currentThread().isInterrupted() || (progress != null && progress.isCancelled())) {
            throw new IOException("Import cancelled.");
        }
    }

    private static void deleteTree(File path) {
        if (path == null || !path.exists()) {
            return;
        }
        File[] children = path.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteTree(child);
            }
        }
        path.delete();
    }
}
