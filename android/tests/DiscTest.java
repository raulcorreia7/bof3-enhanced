package org.bof3.port;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicLong;

final class DiscIndex {
    static final Disc.Track[] TRACKS = {
        new Disc.Track("sample.cue", 3, "a9993e364706816aba3e25717850c26c9cd0d89d"),
        new Disc.Track("first.bin", 3, "a9993e364706816aba3e25717850c26c9cd0d89d"),
        new Disc.Track("second.bin", 3, "a9993e364706816aba3e25717850c26c9cd0d89d")
    };
}

public final class DiscTest {
    private static ByteArrayInputStream data(String text) {
        return new ByteArrayInputStream(text.getBytes(StandardCharsets.US_ASCII));
    }

    private static void deleteAll(File path) throws IOException {
        if (!path.exists()) {
            return;
        }
        File[] children = path.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteAll(child);
            }
        }
        Files.delete(path.toPath());
    }

    public static void main(String[] args) throws IOException {
        File root = Files.createTempDirectory("disc-test").toFile();
        try {
            Disc.Status initial = Disc.inspect(root);
            if (initial.installed || initial.presentTracks != 0 || initial.totalTracks != 3
                || initial.expectedBytes != 9L) {
                throw new AssertionError("Unexpected initial status: " + initial.summary);
            }

            // Invalid imports leave no partial staging or disc directory.
            for (String invalid : new String[] {"", "ab", "abcd", "xyz", null}) {
                try {
                    Disc.install(root, name -> {
                        if (!name.equals("second.bin")) return data("abc");
                        return invalid == null ? null : data(invalid);
                    });
                    throw new AssertionError("Invalid input accepted.");
                } catch (IOException expected) {
                    if (Disc.cue(root).exists() || new File(root, "disc-import").exists()
                        || new File(root, "disc-backup").exists()) {
                        throw new AssertionError("Partial import survived.");
                    }
                }
            }

            // Valid import reports monotonic progress through all tracks.
            AtomicLong lastBytes = new AtomicLong(-1L);
            AtomicInteger lastTrack = new AtomicInteger(0);
            AtomicInteger callbacks = new AtomicInteger(0);
            Disc.install(root, name -> data("abc"), new Disc.Progress() {
                @Override
                public void onProgress(int trackIndex, int trackCount, String trackName,
                                       long bytesDone, long totalBytes) {
                    if (trackCount != 3 || totalBytes != 9L) {
                        throw new AssertionError("Unexpected totals.");
                    }
                    if (trackIndex < lastTrack.get() || bytesDone < lastBytes.get()) {
                        throw new AssertionError("Progress moved backward.");
                    }
                    lastTrack.set(trackIndex);
                    lastBytes.set(bytesDone);
                    callbacks.incrementAndGet();
                }
            });
            if (callbacks.get() == 0 || lastTrack.get() != 3 || lastBytes.get() != 9L) {
                throw new AssertionError("Progress did not complete.");
            }

            Disc.Status ready = Disc.inspect(root);
            if (!ready.installed || ready.presentTracks != 3 || ready.installedBytes != 9L) {
                throw new AssertionError("Expected installed status, got: " + ready.summary);
            }
            Disc.verifyInstalled(root, null);

            File disc = Disc.cue(root).getParentFile();
            for (Disc.Track track : DiscIndex.TRACKS) {
                File file = new File(disc, track.name);
                if (!Arrays.equals(Files.readAllBytes(file.toPath()), new byte[] {97, 98, 99})) {
                    throw new AssertionError("Incorrect file contents.");
                }
            }

            // Failed replacement must preserve existing valid disc cleanly.
            try {
                Disc.install(root, name -> name.equals("second.bin") ? data("xyz") : data("abc"));
                throw new AssertionError("Bad replacement accepted.");
            } catch (IOException expected) {
                Disc.verifyInstalled(root, null);
                if (new File(root, "disc-import").exists() || new File(root, "disc-backup").exists()) {
                    throw new AssertionError("Leftover staging/backup after failed replace.");
                }
            }

            // Cancelled replacement must clean up staging and preserve existing valid disc.
            AtomicBoolean cancelled = new AtomicBoolean(false);
            try {
                Disc.install(root, name -> data("abc"), new Disc.Progress() {
                    @Override
                    public void onProgress(int trackIndex, int trackCount, String trackName,
                                           long bytesDone, long totalBytes) {
                        if (trackIndex == 2) {
                            cancelled.set(true);
                        }
                    }

                    @Override
                    public boolean isCancelled() {
                        return cancelled.get();
                    }
                });
                throw new AssertionError("Cancelled import succeeded.");
            } catch (IOException expected) {
                if (!expected.getMessage().toLowerCase().contains("cancel")) {
                    throw new AssertionError("Expected cancel error, got: " + expected.getMessage());
                }
                Disc.verifyInstalled(root, null);
            }

            // Valid replacement swaps atomically.
            Disc.install(root, name -> data("abc"));
            Disc.verifyInstalled(root, null);
            if (new File(root, "disc-backup").exists() || new File(root, "disc-import").exists()) {
                throw new AssertionError("Leftover staging/backup after successful replace.");
            }

            // Corrupt installed track is caught by both inspect() and verifyInstalled().
            File second = new File(disc, "second.bin");
            Files.write(second.toPath(), new byte[] {97, 98});
            if (Disc.inspect(root).installed) {
                throw new AssertionError("Truncated track reported as installed.");
            }
            try {
                Disc.verifyInstalled(root, null);
                throw new AssertionError("Corrupt track passed verification.");
            } catch (IOException expected) {
                if (!expected.getMessage().contains("second.bin")) {
                    throw new AssertionError("Error should name corrupt track: " + expected.getMessage());
                }
            }

            Files.write(second.toPath(), new byte[] {120, 121, 122});
            try {
                Disc.verifyInstalled(root, null);
                throw new AssertionError("Checksum-corrupt track passed verification.");
            } catch (IOException expected) {
                if (!expected.getMessage().toLowerCase().contains("checksum")) {
                    throw new AssertionError("Expected checksum error, got: " + expected.getMessage());
                }
            }
        } finally {
            deleteAll(root);
        }

        // SAF tree resolution: root match, 1-level subdir scan, and partial fallback.
        List<Disc.TreeEntry> rootDirect = Arrays.asList(
            new Disc.TreeEntry("sample.cue", "id-cue", false),
            new Disc.TreeEntry("first.bin", "id-1", false),
            new Disc.TreeEntry("SECOND.BIN", "id-2", false));
        Map<String, String> directMap = Disc.resolveTreeDirectory(rootDirect, dirId -> {
            throw new AssertionError("Should not list subdirs when root has all tracks.");
        });
        if (!"id-cue".equals(directMap.get("sample.cue"))
            || !"id-1".equals(directMap.get("first.bin"))
            || !"id-2".equals(directMap.get("second.bin"))) {
            throw new AssertionError("Root match failed: " + directMap);
        }

        List<Disc.TreeEntry> parentEntries = Arrays.asList(
            new Disc.TreeEntry("unrelated", "dir-empty", true),
            new Disc.TreeEntry("bof3-us", "dir-game", true));
        Map<String, String> subMap = Disc.resolveTreeDirectory(parentEntries, dirId -> {
            if ("dir-empty".equals(dirId)) {
                return Collections.singletonList(
                    new Disc.TreeEntry("readme.txt", "id-readme", false));
            }
            if ("dir-game".equals(dirId)) {
                return Arrays.asList(
                    new Disc.TreeEntry("sample.cue", "sub-cue", false),
                    new Disc.TreeEntry("first.bin", "sub-1", false),
                    new Disc.TreeEntry("second.bin", "sub-2", false));
            }
            return Collections.emptyList();
        });
        if (subMap.size() != 3 || !"sub-cue".equals(subMap.get("sample.cue"))) {
            throw new AssertionError("1-level subdir scan failed: " + subMap);
        }

        Map<String, String> partialMap = Disc.resolveTreeDirectory(
            Collections.singletonList(new Disc.TreeEntry("sample.cue", "only-cue", false)),
            dirId -> Collections.emptyList());
        if (partialMap.size() != 1 || !"only-cue".equals(partialMap.get("sample.cue"))) {
            throw new AssertionError("Partial fallback failed: " + partialMap);
        }

        // Renderer sanitization and GPU version formatting helpers.
        if (!"auto".equals(Disc.sanitizeRendererMode(null))
            || !"auto".equals(Disc.sanitizeRendererMode("bogus"))
            || !"vulkan".equals(Disc.sanitizeRendererMode(" Vulkan "))
            || !"opengles".equals(Disc.sanitizeRendererMode("gles"))
            || !"opengles".equals(Disc.sanitizeRendererMode("OpenGL"))
            || !"opengles".equals(Disc.sanitizeRendererMode("opengles"))
            || !"software".equals(Disc.sanitizeRendererMode("SOFTWARE"))) {
            throw new AssertionError("sanitizeRendererMode returned unexpected value.");
        }
        if (!"OpenGL ES 3.2".equals(Disc.formatGlEsVersion(0x00030002))
            || !"OpenGL ES 3.0".equals(Disc.formatGlEsVersion(0x00030000))
            || !"Unavailable".equals(Disc.formatGlEsVersion(0))) {
            throw new AssertionError("formatGlEsVersion returned unexpected value.");
        }
        if (!"Vulkan 1.3".equals(Disc.formatVulkanVersion(true, true, true, true, true))
            || !"Vulkan 1.1".equals(Disc.formatVulkanVersion(false, false, true, true, true))
            || !"Vulkan".equals(Disc.formatVulkanVersion(false, false, false, false, true))
            || Disc.formatVulkanVersion(false, false, false, false, false) != null) {
            throw new AssertionError("formatVulkanVersion returned unexpected value.");
        }
    }
}
