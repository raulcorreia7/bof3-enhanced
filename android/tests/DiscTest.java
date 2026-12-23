package org.bof3.port;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicLong;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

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

    private static byte[] buildZip(Map<String, byte[]> entries) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zos = new ZipOutputStream(out)) {
            for (Map.Entry<String, byte[]> e : entries.entrySet()) {
                ZipEntry ze = new ZipEntry(e.getKey());
                zos.putNextEntry(ze);
                if (e.getValue() != null) {
                    zos.write(e.getValue());
                }
                zos.closeEntry();
            }
        }
        return out.toByteArray();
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

    private static void testRedumpExactFlow() throws IOException {
        File root = Files.createTempDirectory("disc-redump-test").toFile();
        try {
            Disc.Status initial = Disc.inspect(root);
            if (initial.installed || initial.redumpExact || initial.presentTracks != 0
                || initial.totalTracks != 3 || initial.expectedBytes != 9L) {
                throw new AssertionError("Unexpected initial status: " + initial.summary);
            }
            if (Disc.primaryDisc(root).exists()) {
                throw new AssertionError("Empty install should not have existing primaryDisc.");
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
                    if (Disc.primaryDisc(root).exists() || new File(root, "disc-import").exists()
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
            if (!ready.installed || !ready.redumpExact || ready.presentTracks != 3
                || ready.installedBytes != 9L) {
                throw new AssertionError("Expected installed status, got: " + ready.summary);
            }
            if (!"sample.cue".equals(Disc.primaryDisc(root).getName())) {
                throw new AssertionError("Unexpected primaryDisc: " + Disc.primaryDisc(root));
            }
            Disc.verifyInstalled(root, null);

            File disc = Disc.primaryDisc(root).getParentFile();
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

            // Even if the Redump CUE holds valid FILE lines, a size-damaged track must stay invalid.
            File redumpCue = new File(disc, "sample.cue");
            Files.write(redumpCue.toPath(),
                "FILE \"first.bin\" BINARY\nFILE \"second.bin\" BINARY\n"
                    .getBytes(StandardCharsets.US_ASCII));
            Disc.Status damagedRedump = Disc.inspect(root);
            if (damagedRedump.installed || !"Redump US".equals(damagedRedump.formatLabel)) {
                throw new AssertionError(
                    "Damaged Redump CUE should not report ready: " + damagedRedump.summary);
            }
        } finally {
            deleteAll(root);
        }
    }

    private static void testCustomCueAndSingleImages() throws IOException {
        // Case-insensitive FILE parser checks.
        List<String> parsed = Disc.parseCueTrackFiles(
            "\uFEFFCATALOG 0000000000000\r\n"
            + "file \"My Game (Track 1).bin\" BINARY\r\n"
            + "  TRACK 01 MODE2/2352\r\n"
            + "File track2.IMG binary\r\n"
            + "FILE \"../escape.bin\" BINARY\r\n"
            + "FILE \"MY GAME (TRACK 1).BIN\" BINARY\r\n");
        if (parsed.size() != 2
            || !"My Game (Track 1).bin".equals(parsed.get(0))
            || !"track2.IMG".equals(parsed.get(1))) {
            throw new AssertionError("Unexpected parsed CUE tracks: " + parsed);
        }

        // Custom .cue + .bin import (folder and multi-file style with mismatched filename case).
        File root = Files.createTempDirectory("disc-custom-test").toFile();
        try {
            String cueText = "FILE \"Custom Track.BIN\" BINARY\n  TRACK 01 MODE2/2352\n";
            List<Disc.NamedEntry> entries = Arrays.asList(
                new Disc.NamedEntry("my_bof3.cue", "cue-id", "sub", 2),
                new Disc.NamedEntry("custom track.bin", "bin-id", "sub", 2));
            Disc.Status status = Disc.installUniversal(root, entries, id -> {
                if ("cue-id".equals(id)) return data(cueText);
                if ("bin-id".equals(id)) return data("0123456789abcdef");
                return null;
            }, null);
            if (!status.installed || status.redumpExact || !"CUE + BIN".equals(status.formatLabel)) {
                throw new AssertionError("Unexpected custom CUE status: " + status.summary);
            }
            File primary = Disc.primaryDisc(root);
            if (!"my_bof3.cue".equals(primary.getName())) {
                throw new AssertionError("primaryDisc should return my_bof3.cue, got " + primary);
            }
            File copiedTrack = new File(primary.getParentFile(), "Custom Track.BIN");
            if (!copiedTrack.isFile()) {
                throw new AssertionError("Track should preserve CUE casing on disk.");
            }
            Disc.Status verified = Disc.verifyInstalled(root, null);
            if (!verified.installed) {
                throw new AssertionError("Custom CUE failed verifyInstalled.");
            }

            // Missing referenced track must fail cleanly and keep existing install intact.
            try {
                Disc.installUniversal(root, Collections.singletonList(
                    new Disc.NamedEntry("broken.cue", "broken-id", "", 0)),
                    id -> data("FILE \"missing.bin\" BINARY\n"), null);
                throw new AssertionError("Incomplete CUE should fail.");
            } catch (IOException expected) {
                if (!"my_bof3.cue".equals(Disc.primaryDisc(root).getName())) {
                    throw new AssertionError("Failed import clobbered valid custom CUE.");
                }
            }

            // Single .iso image import.
            Disc.Status isoStatus = Disc.installUniversal(root, Collections.singletonList(
                new Disc.NamedEntry("BreathOfFire3.iso", "iso-id", "", 0)),
                id -> data("ISOIMAGE"), null);
            if (!isoStatus.installed || isoStatus.redumpExact || !"ISO".equals(isoStatus.formatLabel)
                || !"BreathOfFire3.iso".equals(Disc.primaryDisc(root).getName())) {
                throw new AssertionError("ISO import failed: " + isoStatus.summary);
            }
            Disc.verifyInstalled(root, null);

            // Single .bfs image import.
            Disc.Status bfsStatus = Disc.installUniversal(root, Collections.singletonList(
                new Disc.NamedEntry("bof3_custom.bfs", "bfs-id", "", 0)),
                id -> data("BFSIMAGE"), null);
            if (!bfsStatus.installed || bfsStatus.redumpExact || !"BFS".equals(bfsStatus.formatLabel)
                || !"bof3_custom.bfs".equals(Disc.primaryDisc(root).getName())) {
                throw new AssertionError("BFS import failed: " + bfsStatus.summary);
            }
            Disc.verifyInstalled(root, null);
        } finally {
            deleteAll(root);
        }
    }

    private static void testZipImportAndZipSlip() throws IOException {
        File root = Files.createTempDirectory("disc-zip-test").toFile();
        try {
            // Valid ZIP with nested folder containing custom .cue + .bin.
            Map<String, byte[]> goodZip = new HashMap<>();
            goodZip.put("ROMS/BoF3/game.cue",
                "FILE \"disc.bin\" BINARY\n".getBytes(StandardCharsets.UTF_8));
            goodZip.put("ROMS/BoF3/disc.bin",
                "BINARYDATA".getBytes(StandardCharsets.UTF_8));
            byte[] zipBytes = buildZip(goodZip);

            Disc.Status status = Disc.installUniversal(root, Collections.singletonList(
                new Disc.NamedEntry("bof3.zip", "zip-id", "", 0)),
                id -> new ByteArrayInputStream(zipBytes), null);
            if (!status.installed || !"game.cue".equals(Disc.primaryDisc(root).getName())) {
                throw new AssertionError("ZIP CUE+BIN import failed: " + status.summary);
            }
            if (new File(root, "disc-zip-tmp").exists()) {
                throw new AssertionError("ZIP temp directory leaked.");
            }

            // Valid ZIP containing exact Redump US tracks must pass SHA-1 check.
            Map<String, byte[]> redumpZip = new HashMap<>();
            redumpZip.put("sample.cue", "abc".getBytes(StandardCharsets.US_ASCII));
            redumpZip.put("first.bin", "abc".getBytes(StandardCharsets.US_ASCII));
            redumpZip.put("second.bin", "abc".getBytes(StandardCharsets.US_ASCII));
            Disc.Status redumpStatus = Disc.installFromZip(
                root, new ByteArrayInputStream(buildZip(redumpZip)), null);
            if (!redumpStatus.installed || !redumpStatus.redumpExact) {
                throw new AssertionError("ZIP Redump import should verify exact SHA-1.");
            }

            // Zip-slip payloads must be rejected without touching existing disc or escaping.
            for (String badEntry : new String[] {
                "../evil.bin",
                "sub/../../evil.bin",
                "/abs/evil.bin",
                "C:\\win\\evil.bin"
            }) {
                Map<String, byte[]> badZip = new HashMap<>();
                badZip.put(badEntry, "pwn".getBytes(StandardCharsets.UTF_8));
                try {
                    Disc.installFromZip(root, new ByteArrayInputStream(buildZip(badZip)), null);
                    throw new AssertionError("Zip-slip entry was accepted: " + badEntry);
                } catch (IOException expected) {
                    if (!expected.getMessage().toLowerCase().contains("unsafe")) {
                        throw new AssertionError("Unexpected error for " + badEntry + ": "
                            + expected.getMessage());
                    }
                    if (new File(root.getParentFile(), "evil.bin").exists()
                        || new File(root, "disc-zip-tmp").exists()) {
                        throw new AssertionError("Zip-slip left artifact behind: " + badEntry);
                    }
                }
            }
        } finally {
            deleteAll(root);
        }
    }

    private static void testDepthThreeTreeScan() throws IOException {
        List<Disc.TreeEntry> rootDirect = Arrays.asList(
            new Disc.TreeEntry("sample.cue", "id-cue", false),
            new Disc.TreeEntry("first.bin", "id-1", false),
            new Disc.TreeEntry("SECOND.BIN", "id-2", false));
        Map<String, String> directMap = Disc.resolveTreeDirectory(rootDirect, dirId -> {
            throw new AssertionError("Should not descend when root has no subdirs.");
        });
        if (!"id-cue".equals(directMap.get("sample.cue"))
            || !"id-1".equals(directMap.get("first.bin"))
            || !"id-2".equals(directMap.get("second.bin"))) {
            throw new AssertionError("Root match failed: " + directMap);
        }

        // Nested 3 levels deep: root -> d1 -> d2 -> d3 -> tracks (+ cycle guard).
        List<Disc.TreeEntry> top = Collections.singletonList(
            new Disc.TreeEntry("roms", "d1", true));
        Map<String, String> deepMap = Disc.resolveTreeDirectory(top, dirId -> {
            if ("d1".equals(dirId)) {
                return Arrays.asList(
                    new Disc.TreeEntry("loop", "d1", true),
                    new Disc.TreeEntry("ps1", "d2", true));
            }
            if ("d2".equals(dirId)) {
                return Collections.singletonList(new Disc.TreeEntry("bof3", "d3", true));
            }
            if ("d3".equals(dirId)) {
                return Arrays.asList(
                    new Disc.TreeEntry("sample.cue", "deep-cue", false),
                    new Disc.TreeEntry("first.bin", "deep-1", false),
                    new Disc.TreeEntry("second.bin", "deep-2", false));
            }
            return Collections.emptyList();
        });
        if (deepMap.size() != 3 || !"deep-cue".equals(deepMap.get("sample.cue"))) {
            throw new AssertionError("Depth-3 subdir scan failed: " + deepMap);
        }

        // Depth 4 must not be scanned when maxDepth == 3.
        List<Disc.NamedEntry> tooDeep = Disc.scanTree(top, dirId -> {
            if ("d1".equals(dirId)) return Collections.singletonList(new Disc.TreeEntry("a", "d2", true));
            if ("d2".equals(dirId)) return Collections.singletonList(new Disc.TreeEntry("b", "d3", true));
            if ("d3".equals(dirId)) return Collections.singletonList(new Disc.TreeEntry("c", "d4", true));
            if ("d4".equals(dirId)) return Collections.singletonList(new Disc.TreeEntry("hidden.iso", "x", false));
            return Collections.emptyList();
        }, Disc.MAX_SCAN_DEPTH);
        if (!tooDeep.isEmpty()) {
            throw new AssertionError("Expected depth-4 file to be ignored, got: " + tooDeep.size());
        }
    }

    private static void testRendererAndVersionHelpers() {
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

    public static void main(String[] args) throws IOException {
        testRedumpExactFlow();
        testCustomCueAndSingleImages();
        testZipImportAndZipSlip();
        testDepthThreeTreeScan();
        testRendererAndVersionHelpers();
    }
}
