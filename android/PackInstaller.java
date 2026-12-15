package org.bof3.port;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.HashSet;
import java.util.Set;
import java.util.function.Predicate;

final class PackInstaller {
    static final String STAMP_FILE = ".packs-stamp";

    interface AssetSource {
        String[] list(String directory) throws IOException;
        InputStream open(String assetPath) throws IOException;
    }

    static boolean isLanguagePack(String name) {
        return "languages.pk4".equals(name);
    }

    static boolean isModPack(String name) {
        return name.endsWith(".pk4") && !isLanguagePack(name);
    }

    static boolean needsExtraction(File stampFile, String expectedStamp) {
        if (expectedStamp == null || expectedStamp.isEmpty() || !stampFile.isFile()) {
            return true;
        }
        try {
            String current = Files.readString(stampFile.toPath(), StandardCharsets.UTF_8).trim();
            return !expectedStamp.equals(current);
        } catch (IOException e) {
            return true;
        }
    }

    static void writeStamp(File stampFile, String stamp) throws IOException {
        if (stamp == null || stamp.isEmpty()) return;
        File temp = new File(stampFile.getParentFile(), stampFile.getName() + ".tmp");
        try (FileOutputStream out = new FileOutputStream(temp)) {
            out.write(stamp.getBytes(StandardCharsets.UTF_8));
            out.getFD().sync();
        }
        if (!temp.renameTo(stampFile)) {
            temp.delete();
            throw new IOException("Cannot update " + stampFile);
        }
    }

    static boolean syncAll(File filesDir, String expectedStamp, AssetSource source) throws IOException {
        File stampFile = new File(filesDir, STAMP_FILE);
        if (!needsExtraction(stampFile, expectedStamp)) {
            return false;
        }
        syncDirectory(filesDir, "languages", "languages", PackInstaller::isLanguagePack, source);
        syncDirectory(filesDir, "mods", "bundled-mods", PackInstaller::isModPack, source);
        writeStamp(stampFile, expectedStamp);
        return true;
    }

    private static void syncDirectory(File filesDir, String assetDirectory, String localDirectory,
                                      Predicate<String> isPack, AssetSource source) throws IOException {
        String[] assets = source.list(assetDirectory);
        Set<String> bundled = new HashSet<>();
        if (assets != null) {
            for (String name : assets) {
                if (isPack.test(name)) bundled.add(name);
            }
        }

        File directory = new File(filesDir, localDirectory);
        if (!directory.isDirectory()) {
            if (bundled.isEmpty()) return;
            if (!directory.mkdirs() && !directory.isDirectory()) {
                throw new IOException("Cannot create " + directory);
            }
        }
        for (String name : bundled) {
            copyAtomic(source, assetDirectory + "/" + name, new File(directory, name));
        }

        File[] installed = directory.listFiles();
        if (installed == null) throw new IOException("Cannot list " + directory);
        for (File file : installed) {
            if (file.isFile() && isPack.test(file.getName()) && !bundled.contains(file.getName())) {
                file.delete();
            }
        }
    }

    private static void copyAtomic(AssetSource source, String asset, File destination) throws IOException {
        File temp = new File(destination.getParentFile(), destination.getName() + ".tmp");
        try (InputStream input = source.open(asset);
             FileOutputStream output = new FileOutputStream(temp)) {
            byte[] buffer = new byte[16 * 1024];
            int count;
            while ((count = input.read(buffer)) != -1) {
                output.write(buffer, 0, count);
            }
            output.getFD().sync();
        } catch (IOException e) {
            temp.delete();
            throw e;
        }
        if (!temp.renameTo(destination)) {
            temp.delete();
            throw new IOException("Cannot replace " + destination);
        }
    }
}
