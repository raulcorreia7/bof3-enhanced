package org.bof3.port;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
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
    }
}
