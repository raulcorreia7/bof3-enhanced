package org.bof3.port;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;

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

    public static void main(String[] args) throws IOException {
        File root = Files.createTempDirectory("disc-test").toFile();
        for (String invalid : new String[] {"", "ab", "abcd", "xyz", null}) {
            try {
                Disc.install(root, name -> {
                    if (!name.equals("second.bin")) return data("abc");
                    return invalid == null ? null : data(invalid);
                });
                throw new AssertionError("Invalid input accepted.");
            } catch (IOException expected) {
                if (Disc.cue(root).exists() || new File(root, "disc-import").exists()) {
                    throw new AssertionError("Partial import survived.");
                }
            }
        }
        Disc.install(root, name -> data("abc"));
        File disc = Disc.cue(root).getParentFile();
        for (Disc.Track track : DiscIndex.TRACKS) {
            File file = new File(disc, track.name);
            if (!Arrays.equals(Files.readAllBytes(file.toPath()), new byte[] {97, 98, 99})) {
                throw new AssertionError("Incorrect file contents.");
            }
            Files.delete(file.toPath());
        }
        Files.delete(disc.toPath());
        Files.delete(root.toPath());
    }
}
