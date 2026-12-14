package org.bof3.port;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;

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

    static File cue(File files) {
        return new File(new File(files, "disc"), DiscIndex.TRACKS[0].name);
    }

    // Only the pinned filenames become local paths. Never follow paths supplied by a CUE.
    static void install(File files, Source source) throws IOException {
        File staging = new File(files, "disc-import");
        if (!staging.mkdir() && !staging.isDirectory()) {
            throw new IOException("Cannot create the import folder.");
        }
        try {
            for (Track track : DiscIndex.TRACKS) {
                try (InputStream input = source.open(track.name)) {
                    if (input == null) throw new IOException("Cannot open " + track.name);
                    copy(track, input, new File(staging, track.name));
                }
            }
            if (!staging.renameTo(new File(files, "disc"))) {
                throw new IOException("Cannot finish the import.");
            }
        } finally {
            for (Track track : DiscIndex.TRACKS) new File(staging, track.name).delete();
            staging.delete();
        }
    }

    private static void copy(Track track, InputStream input, File file) throws IOException {
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-1");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        byte[] buffer = new byte[128 * 1024];
        int remaining = track.size;
        try (FileOutputStream output = new FileOutputStream(file)) {
            while (remaining > 0) {
                int count = input.read(buffer, 0, Math.min(remaining, buffer.length));
                if (count <= 0) break;
                digest.update(buffer, 0, count);
                output.write(buffer, 0, count);
                remaining -= count;
            }
            if (remaining != 0 || input.read() != -1 || !Arrays.equals(digest.digest(), track.hash)) {
                throw new IOException("Wrong size or checksum for " + track.name);
            }
            output.getFD().sync();
        }
    }
}
