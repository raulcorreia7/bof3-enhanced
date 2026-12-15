package org.bof3.port;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.atomic.AtomicInteger;

public final class PackInstallerTest {
    private static void deleteTree(File file) throws IOException {
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children != null) {
                for (File child : children) deleteTree(child);
            }
        }
        Files.deleteIfExists(file.toPath());
    }

    public static void main(String[] args) throws IOException {
        if (!PackInstaller.isLanguagePack("languages.pk4")
            || PackInstaller.isLanguagePack("mod.pk4")
            || !PackInstaller.isModPack("balance.pk4")
            || PackInstaller.isModPack("languages.pk4")
            || PackInstaller.isModPack("readme.txt")) {
            throw new AssertionError("Pack filter mismatch.");
        }

        File root = Files.createTempDirectory("pack-installer-test").toFile();
        try {
            Map<String, String[]> dirs = new HashMap<>();
            Map<String, byte[]> files = new HashMap<>();
            dirs.put("languages", new String[] {"languages.pk4", "ignored.txt"});
            dirs.put("mods", new String[] {"alpha.pk4", "languages.pk4", "beta.pk4"});
            files.put("languages/languages.pk4", "lang-v1".getBytes(StandardCharsets.UTF_8));
            files.put("mods/alpha.pk4", "alpha-v1".getBytes(StandardCharsets.UTF_8));
            files.put("mods/beta.pk4", "beta-v1".getBytes(StandardCharsets.UTF_8));

            AtomicInteger openCount = new AtomicInteger();
            PackInstaller.AssetSource source = new PackInstaller.AssetSource() {
                @Override public String[] list(String directory) {
                    return dirs.get(directory);
                }

                @Override public InputStream open(String assetPath) throws IOException {
                    openCount.incrementAndGet();
                    byte[] data = files.get(assetPath);
                    if (data == null) throw new IOException("Missing " + assetPath);
                    return new ByteArrayInputStream(data);
                }
            };

            if (!PackInstaller.syncAll(root, "3:1000", source)) {
                throw new AssertionError("First launch should extract.");
            }
            if (openCount.get() != 3) {
                throw new AssertionError("Expected 3 asset opens, got " + openCount.get());
            }
            if (!new File(root, "languages/languages.pk4").isFile()
                || !new File(root, "bundled-mods/alpha.pk4").isFile()
                || !new File(root, "bundled-mods/beta.pk4").isFile()) {
                throw new AssertionError("Extracted packs missing.");
            }

            // Second launch with unchanged stamp must perform zero copies.
            if (PackInstaller.syncAll(root, "3:1000", source)) {
                throw new AssertionError("Repeat launch with identical stamp should skip.");
            }
            if (openCount.get() != 3) {
                throw new AssertionError("Repeat launch unexpectedly opened assets.");
            }

            // Version bump re-extracts updated packs and prunes removed ones.
            dirs.put("mods", new String[] {"alpha.pk4"});
            files.put("mods/alpha.pk4", "alpha-v2".getBytes(StandardCharsets.UTF_8));
            if (!PackInstaller.syncAll(root, "4:2000", source)) {
                throw new AssertionError("Updated stamp should re-extract.");
            }
            if (openCount.get() != 5) {
                throw new AssertionError("Expected 5 total opens after update, got " + openCount.get());
            }
            String updated = Files.readString(new File(root, "bundled-mods/alpha.pk4").toPath(), StandardCharsets.UTF_8);
            if (!"alpha-v2".equals(updated)) {
                throw new AssertionError("Updated pack content mismatch.");
            }
            if (new File(root, "bundled-mods/beta.pk4").exists()) {
                throw new AssertionError("Removed bundled pack was not pruned.");
            }
        } finally {
            deleteTree(root);
        }
    }
}
