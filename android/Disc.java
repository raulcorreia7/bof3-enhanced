package org.bof3.port;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class Disc {
    static final int MAX_SCAN_DEPTH = 3;
    private static final int MAX_ZIP_ENTRIES = 256;
    private static final long MAX_ZIP_BYTES = 2L * 1024L * 1024L * 1024L;
    private static final int MAX_CUE_BYTES = 1024 * 1024;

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

    interface EntryOpener {
        InputStream open(String id) throws IOException;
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
        final boolean redumpExact;
        final String formatLabel;
        final String primaryName;
        final int presentTracks;
        final int totalTracks;
        final long installedBytes;
        final long expectedBytes;
        final String summary;

        Status(boolean installed, boolean redumpExact, String formatLabel, String primaryName,
               int presentTracks, int totalTracks,
               long installedBytes, long expectedBytes, String summary) {
            this.installed = installed;
            this.redumpExact = redumpExact;
            this.formatLabel = formatLabel;
            this.primaryName = primaryName;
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

    static final class NamedEntry {
        final String name;
        final String id;
        final String parentId;
        final int depth;

        NamedEntry(String name, String id, String parentId, int depth) {
            this.name = name;
            this.id = id;
            this.parentId = parentId == null ? "" : parentId;
            this.depth = depth;
        }
    }

    interface SubdirLister {
        List<TreeEntry> list(String directoryId) throws IOException;
    }

    private static final class ScanNode {
        final String parentId;
        final List<TreeEntry> entries;
        final int depth;

        ScanNode(String parentId, List<TreeEntry> entries, int depth) {
            this.parentId = parentId;
            this.entries = entries;
            this.depth = depth;
        }
    }

    private static final class PlannedTrack {
        final NamedEntry entry;
        final String targetName;

        PlannedTrack(NamedEntry entry, String targetName) {
            this.entry = entry;
            this.targetName = targetName;
        }
    }

    private static final String DISC_DIR = "disc";
    private static final String STAGING_DIR = "disc-import";
    private static final String BACKUP_DIR = "disc-backup";
    private static final String ZIP_TEMP_DIR = "disc-zip-tmp";
    private static final long PROGRESS_STEP_BYTES = 512L * 1024L;
    private static final String[] SINGLE_IMAGE_EXTENSIONS = {".iso", ".img", ".bin", ".bfs"};

    static File primaryDisc(File files) {
        File dir = new File(files, DISC_DIR);
        File redumpCue = new File(dir, DiscIndex.TRACKS[0].name);
        if (redumpCue.isFile()) {
            return redumpCue;
        }
        File custom = findPrimaryDiscFile(dir);
        if (custom != null) {
            return custom;
        }
        return redumpCue;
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
            return new Status(false, false, "None", "", 0, totalTracks, 0L, expected,
                "No disc image installed yet.");
        }

        int redumpPresent = 0;
        int redumpExact = 0;
        long redumpBytes = 0L;
        for (Track track : DiscIndex.TRACKS) {
            File file = new File(dir, track.name);
            if (!file.isFile()) {
                continue;
            }
            redumpPresent++;
            long len = file.length();
            redumpBytes += len;
            if (len == Integer.toUnsignedLong(track.size)) {
                redumpExact++;
            }
        }
        if (redumpExact == totalTracks) {
            return new Status(true, true, "Redump US", DiscIndex.TRACKS[0].name,
                redumpPresent, totalTracks, redumpBytes, expected,
                totalTracks + "/" + totalTracks + " Redump US tracks ready ("
                    + formatMb(redumpBytes) + ")");
        }
        // If all pinned Redump track files are present but size-mismatched, report corruption
        // instead of treating the damaged Redump CUE as a valid custom image.
        if (redumpPresent == totalTracks) {
            return new Status(false, false, "Redump US", DiscIndex.TRACKS[0].name,
                redumpPresent, totalTracks, redumpBytes, expected,
                "Incomplete or damaged disc (" + redumpExact + "/" + totalTracks
                    + " tracks match size).");
        }

        File primary = findPrimaryDiscFile(dir);
        if (primary != null && isCueFile(primary.getName())) {
            try {
                List<String> refs = parseCueTrackFiles(primary);
                if (!refs.isEmpty() && primary.length() > 0L) {
                    int found = 0;
                    long total = primary.length();
                    Map<String, File> byLower = indexDirectoryFiles(dir);
                    for (String ref : refs) {
                        File trackFile = byLower.get(ref.toLowerCase(Locale.ROOT));
                        if (trackFile != null && trackFile.isFile() && trackFile.length() > 0L) {
                            found++;
                            total += trackFile.length();
                        }
                    }
                    int cueTotal = refs.size() + 1;
                    int cuePresent = found + 1;
                    if (found == refs.size()) {
                        return new Status(true, false, "CUE + BIN", primary.getName(),
                            cuePresent, cueTotal, total, total,
                            primary.getName() + " (" + refs.size()
                                + (refs.size() == 1 ? " track, " : " tracks, ")
                                + formatMb(total) + ")");
                    }
                    return new Status(false, false, "CUE + BIN", primary.getName(),
                        cuePresent, cueTotal, total, total,
                        "Incomplete CUE disc (" + found + "/" + refs.size()
                            + " referenced tracks present).");
                }
            } catch (IOException ignored) {
                return new Status(false, false, "CUE + BIN", primary.getName(),
                    1, 1, primary.length(), primary.length(),
                    "Could not read CUE sheet: " + primary.getName());
            }
        }

        if (primary != null && isSupportedSingleImage(primary.getName())) {
            long len = primary.length();
            String fmt = singleImageFormat(primary.getName());
            if (len > 0L) {
                return new Status(true, false, fmt, primary.getName(), 1, 1, len, len,
                    primary.getName() + " (" + formatMb(len) + ")");
            }
            return new Status(false, false, fmt, primary.getName(), 1, 1, 0L, 0L,
                "Installed image is empty: " + primary.getName());
        }

        if (redumpPresent > 0) {
            return new Status(false, false, "Redump US", DiscIndex.TRACKS[0].name,
                redumpPresent, totalTracks, redumpBytes, expected,
                "Incomplete or damaged disc (" + redumpExact + "/" + totalTracks
                    + " tracks match size).");
        }
        return new Status(false, false, "None", "", 0, totalTracks, 0L, expected,
            "No disc image installed yet.");
    }

    static void install(File files, Source source) throws IOException {
        install(files, source, null);
    }

    // Only the pinned filenames become local paths during Redump verification/install.
    static void install(File files, Source source, Progress progress) throws IOException {
        File staging = prepareStaging(files);
        long expectedTotal = totalBytes();
        long completedBeforeTrack = 0L;
        boolean swapped = false;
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
            swapStagingIntoPlace(files, staging);
            swapped = true;
        } finally {
            if (!swapped) {
                deleteTree(staging);
            }
        }
    }

    static Status installUniversal(File files, List<NamedEntry> entries,
                                   EntryOpener opener, Progress progress) throws IOException {
        return installUniversalInternal(files, entries, opener, progress, true);
    }

    private static Status installUniversalInternal(File files, List<NamedEntry> entries,
                                                   EntryOpener opener, Progress progress,
                                                   boolean allowZip) throws IOException {
        checkCancelled(progress);
        if (entries == null || entries.isEmpty()) {
            throw new IOException("No supported disc files were found.");
        }

        // 1. Prefer exact pinned Redump US track set (full size + SHA-1 verification).
        Map<String, NamedEntry> redumpMatches = matchRedumpEntries(entries);
        if (redumpMatches.size() == DiscIndex.TRACKS.length) {
            install(files, name -> {
                NamedEntry match = redumpMatches.get(name);
                if (match == null) {
                    throw new IOException("Missing " + name);
                }
                return opener.open(match.id);
            }, progress);
            return inspect(files);
        }

        // 2. Try any .cue sheet plus its referenced tracks.
        List<NamedEntry> cues = new ArrayList<>();
        for (NamedEntry entry : entries) {
            if (entry != null && entry.name != null && isCueFile(entry.name)) {
                cues.add(entry);
            }
        }
        cues.sort(Comparator.comparingInt((NamedEntry e) -> e.depth)
            .thenComparing(e -> e.name.toLowerCase(Locale.ROOT)));

        IOException firstCueError = null;
        for (NamedEntry cueEntry : cues) {
            checkCancelled(progress);
            byte[] cueBytes;
            try (InputStream in = opener.open(cueEntry.id)) {
                if (in == null) {
                    firstCueError = keepFirst(firstCueError,
                        new IOException("Cannot open " + cueEntry.name));
                    continue;
                }
                cueBytes = readBoundedBytes(in, MAX_CUE_BYTES, cueEntry.name);
            }
            if (cueBytes.length == 0) {
                firstCueError = keepFirst(firstCueError,
                    new IOException("CUE sheet is empty: " + cueEntry.name));
                continue;
            }
            List<String> trackRefs = parseCueTrackFiles(
                new String(cueBytes, StandardCharsets.UTF_8));
            if (trackRefs.isEmpty()) {
                firstCueError = keepFirst(firstCueError,
                    new IOException("CUE sheet lists no FILE tracks: " + cueEntry.name));
                continue;
            }
            List<PlannedTrack> resolved = resolveCueTracks(cueEntry, trackRefs, entries);
            if (resolved == null) {
                firstCueError = keepFirst(firstCueError,
                    new IOException("Missing track file(s) referenced by " + cueEntry.name));
                continue;
            }
            installCustomCue(files, cueEntry, cueBytes, resolved, opener, progress);
            return inspect(files);
        }

        // 3. Try a single standalone disc image (.iso, .img, .bin, .bfs).
        NamedEntry bestImage = selectBestSingleImage(entries);
        if (bestImage != null) {
            installSingleImage(files, bestImage, opener, progress);
            return inspect(files);
        }

        // 4. Try a .zip archive containing a disc layout.
        if (allowZip) {
            NamedEntry bestZip = selectBestZip(entries);
            if (bestZip != null) {
                try (InputStream zipStream = opener.open(bestZip.id)) {
                    if (zipStream == null) {
                        throw new IOException("Cannot open " + bestZip.name);
                    }
                    return installFromZip(files, zipStream, progress);
                }
            }
        }

        if (firstCueError != null) {
            throw firstCueError;
        }
        throw new IOException("No supported disc image found (.cue+.bin, .iso, .img, .bin, .bfs, .zip).");
    }

    static Status installFromZip(File files, InputStream zipStream, Progress progress)
            throws IOException {
        File extractDir = new File(files, ZIP_TEMP_DIR);
        deleteTree(extractDir);
        if (!extractDir.mkdirs() && !extractDir.isDirectory()) {
            throw new IOException("Cannot create temporary archive folder.");
        }
        try {
            File extractCanon = extractDir.getCanonicalFile();
            List<NamedEntry> extracted = new ArrayList<>();
            Map<String, File> fileMap = new HashMap<>();
            int entryCount = 0;
            long totalExtracted = 0L;
            byte[] buffer = new byte[64 * 1024];

            try (ZipInputStream zis = new ZipInputStream(zipStream)) {
                ZipEntry entry;
                while ((entry = zis.getNextEntry()) != null) {
                    checkCancelled(progress);
                    entryCount++;
                    if (entryCount > MAX_ZIP_ENTRIES) {
                        throw new IOException("Archive contains too many entries.");
                    }
                    String safeRel = validateZipEntryPath(entry.getName(), extractCanon);
                    if (safeRel == null || entry.isDirectory()) {
                        zis.closeEntry();
                        continue;
                    }
                    String firstSegment = safeRel.contains("/")
                        ? safeRel.substring(0, safeRel.indexOf('/')) : safeRel;
                    if ("__MACOSX".equals(firstSegment)) {
                        zis.closeEntry();
                        continue;
                    }
                    File dest = new File(extractCanon, safeRel).getCanonicalFile();
                    ensureInsideDirectory(dest, extractCanon, entry.getName());
                    File parent = dest.getParentFile();
                    if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                        throw new IOException("Cannot create folder for archive entry.");
                    }

                    long entryBytes = 0L;
                    try (FileOutputStream out = new FileOutputStream(dest)) {
                        int count;
                        while ((count = zis.read(buffer)) != -1) {
                            checkCancelled(progress);
                            totalExtracted += count;
                            entryBytes += count;
                            if (totalExtracted > MAX_ZIP_BYTES) {
                                throw new IOException("Archive exceeds maximum supported size.");
                            }
                            out.write(buffer, 0, count);
                            if (progress != null && (entryBytes % PROGRESS_STEP_BYTES < count)) {
                                progress.onProgress(1, 1, dest.getName(), totalExtracted, totalExtracted);
                            }
                        }
                        out.getFD().sync();
                    }
                    zis.closeEntry();

                    int slash = safeRel.lastIndexOf('/');
                    String parentRel = slash >= 0 ? safeRel.substring(0, slash) : "";
                    int depth = countDepth(parentRel);
                    if (depth <= MAX_SCAN_DEPTH && !isZipFile(dest.getName())) {
                        String id = safeRel;
                        fileMap.put(id, dest);
                        extracted.add(new NamedEntry(dest.getName(), id, parentRel, depth));
                    }
                }
            }

            if (extracted.isEmpty()) {
                throw new IOException("ZIP archive contains no supported disc files.");
            }
            return installUniversalInternal(
                files, extracted, id -> {
                    File file = fileMap.get(id);
                    if (file == null || !file.isFile()) {
                        throw new IOException("Missing extracted file: " + id);
                    }
                    return new FileInputStream(file);
                }, progress, false);
        } finally {
            deleteTree(extractDir);
        }
    }

    static Status verifyInstalled(File files, Progress progress) throws IOException {
        File dir = new File(files, DISC_DIR);
        if (!dir.isDirectory()) {
            throw new IOException("No disc image is installed.");
        }

        boolean allRedumpPresent = true;
        int anyRedumpPresent = 0;
        for (Track track : DiscIndex.TRACKS) {
            if (new File(dir, track.name).isFile()) {
                anyRedumpPresent++;
            } else {
                allRedumpPresent = false;
            }
        }
        if (allRedumpPresent) {
            verifyRedumpTracks(dir, progress);
            return inspect(files);
        }

        File primary = findPrimaryDiscFile(dir);
        if (primary != null && isCueFile(primary.getName())) {
            verifyCustomCue(dir, primary, progress);
            return inspect(files);
        }
        if (primary != null && isSupportedSingleImage(primary.getName())) {
            verifySingleFile(primary, 1, 1, 0L, primary.length(), progress);
            return inspect(files);
        }
        if (anyRedumpPresent > 0) {
            verifyRedumpTracks(dir, progress);
            return inspect(files);
        }
        throw new IOException("No disc image is installed.");
    }

    static List<NamedEntry> scanTree(List<TreeEntry> rootEntries,
                                     SubdirLister subdirLister, int maxDepth) throws IOException {
        List<NamedEntry> files = new ArrayList<>();
        Set<String> visitedDirs = new HashSet<>();
        ArrayDeque<ScanNode> queue = new ArrayDeque<>();
        if (rootEntries != null) {
            queue.add(new ScanNode("", rootEntries, 0));
        }
        while (!queue.isEmpty()) {
            ScanNode node = queue.removeFirst();
            for (TreeEntry entry : node.entries) {
                if (entry == null || entry.name == null || entry.documentId == null) {
                    continue;
                }
                if (entry.isDirectory) {
                    if (subdirLister != null && node.depth < maxDepth
                        && visitedDirs.add(entry.documentId)) {
                        List<TreeEntry> children = subdirLister.list(entry.documentId);
                        if (children != null && !children.isEmpty()) {
                            queue.add(new ScanNode(entry.documentId, children, node.depth + 1));
                        }
                    }
                    continue;
                }
                files.add(new NamedEntry(entry.name, entry.documentId, node.parentId, node.depth));
            }
        }
        return files;
    }

    static Map<String, String> resolveTreeDirectory(List<TreeEntry> rootEntries,
                                                    SubdirLister subdirLister) throws IOException {
        List<NamedEntry> scanned = scanTree(rootEntries, subdirLister, MAX_SCAN_DEPTH);
        Map<String, List<NamedEntry>> byParent = new LinkedHashMap<>();
        for (NamedEntry entry : scanned) {
            byParent.computeIfAbsent(entry.parentId, k -> new ArrayList<>()).add(entry);
        }
        int expected = DiscIndex.TRACKS.length;
        Map<String, String> best = new HashMap<>();
        for (List<NamedEntry> group : byParent.values()) {
            Map<String, String> candidate = matchTrackEntries(group);
            if (candidate.size() == expected) {
                return candidate;
            }
            if (candidate.size() > best.size()) {
                best = candidate;
            }
        }
        Map<String, String> combined = matchTrackEntries(scanned);
        if (combined.size() > best.size()) {
            return combined;
        }
        return best;
    }

    static List<String> parseCueTrackFiles(File cueFile) throws IOException {
        try (InputStream in = new FileInputStream(cueFile)) {
            byte[] bytes = readBoundedBytes(in, MAX_CUE_BYTES, cueFile.getName());
            return parseCueTrackFiles(new String(bytes, StandardCharsets.UTF_8));
        }
    }

    static List<String> parseCueTrackFiles(String cueContent) {
        List<String> out = new ArrayList<>();
        Set<String> seenLower = new HashSet<>();
        if (cueContent == null || cueContent.isEmpty()) {
            return out;
        }
        String text = cueContent.charAt(0) == '\uFEFF' ? cueContent.substring(1) : cueContent;
        String[] lines = text.split("\\r?\\n");
        for (String rawLine : lines) {
            String line = rawLine.trim();
            if (line.length() < 5) {
                continue;
            }
            if (!line.regionMatches(true, 0, "FILE", 0, 4)) {
                continue;
            }
            char sep = line.charAt(4);
            if (sep != ' ' && sep != '\t') {
                continue;
            }
            String rest = line.substring(4).trim();
            String rawRef;
            if (rest.startsWith("\"")) {
                int endQuote = rest.indexOf('"', 1);
                if (endQuote <= 1) {
                    continue;
                }
                rawRef = rest.substring(1, endQuote);
            } else {
                int space = -1;
                for (int i = 0; i < rest.length(); i++) {
                    char c = rest.charAt(i);
                    if (c == ' ' || c == '\t') {
                        space = i;
                        break;
                    }
                }
                rawRef = space > 0 ? rest.substring(0, space) : rest;
            }
            String leaf = safeCueLeafName(rawRef);
            if (leaf != null && seenLower.add(leaf.toLowerCase(Locale.ROOT))) {
                out.add(leaf);
            }
        }
        return out;
    }

    static String validateZipEntryPath(String rawName, File targetRootCanonical) throws IOException {
        if (rawName == null || rawName.isEmpty() || rawName.indexOf('\0') >= 0) {
            throw new IOException("Unsafe archive entry name.");
        }
        String normalized = rawName.replace('\\', '/');
        if (normalized.startsWith("/")
            || (normalized.length() >= 2 && Character.isLetter(normalized.charAt(0))
                && normalized.charAt(1) == ':')) {
            throw new IOException("Rejected unsafe path in zip archive: " + rawName);
        }
        String[] parts = normalized.split("/");
        List<String> clean = new ArrayList<>(parts.length);
        for (String part : parts) {
            if (part.isEmpty() || ".".equals(part)) {
                continue;
            }
            if ("..".equals(part)) {
                throw new IOException("Rejected unsafe path in zip archive: " + rawName);
            }
            clean.add(part);
        }
        if (clean.isEmpty()) {
            return null;
        }
        String rel = String.join("/", clean);
        if (targetRootCanonical != null) {
            File resolved = new File(targetRootCanonical, rel).getCanonicalFile();
            ensureInsideDirectory(resolved, targetRootCanonical, rawName);
        }
        return rel;
    }

    static boolean isCueFile(String name) {
        return name != null && name.toLowerCase(Locale.ROOT).endsWith(".cue");
    }

    static boolean isZipFile(String name) {
        return name != null && name.toLowerCase(Locale.ROOT).endsWith(".zip");
    }

    static boolean isSupportedSingleImage(String name) {
        if (name == null) {
            return false;
        }
        String lower = name.toLowerCase(Locale.ROOT);
        for (String ext : SINGLE_IMAGE_EXTENSIONS) {
            if (lower.endsWith(ext)) {
                return true;
            }
        }
        return false;
    }

    static boolean isDiscCandidate(String name) {
        if (name == null) {
            return false;
        }
        if (isCueFile(name) || isSupportedSingleImage(name) || isZipFile(name)) {
            return true;
        }
        for (Track track : DiscIndex.TRACKS) {
            if (track.name.equalsIgnoreCase(name)) {
                return true;
            }
        }
        return false;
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

    private static void verifyRedumpTracks(File dir, Progress progress) throws IOException {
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

    private static void verifyCustomCue(File dir, File cueFile, Progress progress)
            throws IOException {
        if (!cueFile.isFile() || cueFile.length() == 0L) {
            throw new IOException("CUE sheet is empty: " + cueFile.getName());
        }
        List<String> refs = parseCueTrackFiles(cueFile);
        if (refs.isEmpty()) {
            throw new IOException("CUE sheet lists no FILE tracks: " + cueFile.getName());
        }
        Map<String, File> byLower = indexDirectoryFiles(dir);
        List<File> filesToCheck = new ArrayList<>();
        filesToCheck.add(cueFile);
        long total = cueFile.length();
        for (String ref : refs) {
            File trackFile = byLower.get(ref.toLowerCase(Locale.ROOT));
            if (trackFile == null || !trackFile.isFile()) {
                throw new IOException("Missing track referenced by CUE: " + ref);
            }
            if (trackFile.length() == 0L) {
                throw new IOException("Track file is empty: " + trackFile.getName());
            }
            filesToCheck.add(trackFile);
            total += trackFile.length();
        }
        long done = 0L;
        for (int i = 0; i < filesToCheck.size(); i++) {
            File file = filesToCheck.get(i);
            verifySingleFile(file, i + 1, filesToCheck.size(), done, total, progress);
            done += file.length();
        }
    }

    private static void verifySingleFile(File file, int index, int count,
                                         long baseDone, long totalBytes, Progress progress)
            throws IOException {
        if (!file.isFile() || file.length() == 0L) {
            throw new IOException("Disc file is missing or empty: " + file.getName());
        }
        byte[] buffer = new byte[128 * 1024];
        long readTotal = 0L;
        long nextReport = 0L;
        report(progress, index, count, file.getName(), baseDone, totalBytes);
        try (InputStream input = new FileInputStream(file)) {
            int n;
            while ((n = input.read(buffer)) != -1) {
                checkCancelled(progress);
                readTotal += n;
                if (progress != null && readTotal >= nextReport) {
                    report(progress, index, count, file.getName(), baseDone + readTotal, totalBytes);
                    nextReport = readTotal + PROGRESS_STEP_BYTES;
                }
            }
        }
        if (readTotal == 0L) {
            throw new IOException("Disc file is empty: " + file.getName());
        }
        report(progress, index, count, file.getName(), baseDone + readTotal, totalBytes);
    }

    private static void installCustomCue(File files, NamedEntry cueEntry, byte[] cueBytes,
                                         List<PlannedTrack> tracks, EntryOpener opener,
                                         Progress progress) throws IOException {
        File staging = prepareStaging(files);
        boolean swapped = false;
        try {
            String cueLeaf = safeLeafName(cueEntry.name);
            File cueOut = new File(staging, cueLeaf);
            try (FileOutputStream out = new FileOutputStream(cueOut)) {
                out.write(cueBytes);
                out.getFD().sync();
            }
            int totalFiles = tracks.size() + 1;
            report(progress, 1, totalFiles, cueLeaf, cueBytes.length, cueBytes.length);
            for (int i = 0; i < tracks.size(); i++) {
                checkCancelled(progress);
                PlannedTrack planned = tracks.get(i);
                File dest = new File(staging, planned.targetName);
                try (InputStream in = opener.open(planned.entry.id)) {
                    if (in == null) {
                        throw new IOException("Missing track file: " + planned.entry.name);
                    }
                    long copied = copyNonEmpty(in, dest, i + 2, totalFiles, planned.targetName, progress);
                    if (copied == 0L) {
                        throw new IOException("Track file is empty: " + planned.entry.name);
                    }
                }
            }
            checkCancelled(progress);
            swapStagingIntoPlace(files, staging);
            swapped = true;
        } finally {
            if (!swapped) {
                deleteTree(staging);
            }
        }
    }

    private static void installSingleImage(File files, NamedEntry image,
                                           EntryOpener opener, Progress progress)
            throws IOException {
        File staging = prepareStaging(files);
        boolean swapped = false;
        try {
            String targetName = safeLeafName(image.name);
            File dest = new File(staging, targetName);
            try (InputStream in = opener.open(image.id)) {
                if (in == null) {
                    throw new IOException("Cannot open " + image.name);
                }
                long copied = copyNonEmpty(in, dest, 1, 1, targetName, progress);
                if (copied == 0L) {
                    throw new IOException("Disc image is empty: " + image.name);
                }
            }
            checkCancelled(progress);
            swapStagingIntoPlace(files, staging);
            swapped = true;
        } finally {
            if (!swapped) {
                deleteTree(staging);
            }
        }
    }

    private static long copyNonEmpty(InputStream input, File dest, int index, int count,
                                     String label, Progress progress) throws IOException {
        byte[] buffer = new byte[128 * 1024];
        long copied = 0L;
        long nextReport = 0L;
        report(progress, index, count, label, 0L, 0L);
        try (FileOutputStream output = new FileOutputStream(dest)) {
            int n;
            while ((n = input.read(buffer)) != -1) {
                checkCancelled(progress);
                output.write(buffer, 0, n);
                copied += n;
                if (progress != null && copied >= nextReport) {
                    report(progress, index, count, label, copied, copied);
                    nextReport = copied + PROGRESS_STEP_BYTES;
                }
            }
            output.getFD().sync();
        }
        report(progress, index, count, label, copied, copied);
        return copied;
    }

    private static File prepareStaging(File files) throws IOException {
        File staging = new File(files, STAGING_DIR);
        deleteTree(staging);
        if (!staging.mkdirs() && !staging.isDirectory()) {
            throw new IOException("Cannot create the import folder.");
        }
        return staging;
    }

    private static void swapStagingIntoPlace(File files, File staging) throws IOException {
        File target = new File(files, DISC_DIR);
        File backup = new File(files, BACKUP_DIR);
        deleteTree(backup);
        boolean backedUp = false;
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
        deleteTree(backup);
    }

    private static List<PlannedTrack> resolveCueTracks(NamedEntry cueEntry,
                                                       List<String> trackRefs,
                                                       List<NamedEntry> allEntries) {
        Map<String, NamedEntry> sameDir = new HashMap<>();
        Map<String, NamedEntry> anywhere = new HashMap<>();
        for (NamedEntry entry : allEntries) {
            if (entry == null || entry.name == null) {
                continue;
            }
            String lower = entry.name.toLowerCase(Locale.ROOT);
            anywhere.putIfAbsent(lower, entry);
            if (cueEntry.parentId.equals(entry.parentId)) {
                sameDir.putIfAbsent(lower, entry);
            }
        }
        List<PlannedTrack> resolved = new ArrayList<>(trackRefs.size());
        for (String ref : trackRefs) {
            String lower = ref.toLowerCase(Locale.ROOT);
            NamedEntry match = sameDir.get(lower);
            if (match == null) {
                match = anywhere.get(lower);
            }
            if (match == null) {
                return null;
            }
            // Write track using the CUE-referenced filename so case-sensitive filesystems match.
            resolved.add(new PlannedTrack(match, ref));
        }
        return resolved;
    }

    private static NamedEntry selectBestSingleImage(List<NamedEntry> entries) {
        NamedEntry best = null;
        int bestRank = Integer.MAX_VALUE;
        for (NamedEntry entry : entries) {
            if (entry == null || entry.name == null) {
                continue;
            }
            int rank = singleImageRank(entry.name);
            if (rank < 0) {
                continue;
            }
            if (best == null
                || entry.depth < best.depth
                || (entry.depth == best.depth && rank < bestRank)
                || (entry.depth == best.depth && rank == bestRank
                    && entry.name.compareToIgnoreCase(best.name) < 0)) {
                best = entry;
                bestRank = rank;
            }
        }
        return best;
    }

    private static NamedEntry selectBestZip(List<NamedEntry> entries) {
        NamedEntry best = null;
        for (NamedEntry entry : entries) {
            if (entry == null || entry.name == null || !isZipFile(entry.name)) {
                continue;
            }
            if (best == null
                || entry.depth < best.depth
                || (entry.depth == best.depth && entry.name.compareToIgnoreCase(best.name) < 0)) {
                best = entry;
            }
        }
        return best;
    }

    private static Map<String, NamedEntry> matchRedumpEntries(List<NamedEntry> entries) {
        Map<String, List<NamedEntry>> byParent = new LinkedHashMap<>();
        for (NamedEntry entry : entries) {
            if (entry == null || entry.name == null) {
                continue;
            }
            byParent.computeIfAbsent(entry.parentId, k -> new ArrayList<>()).add(entry);
        }
        for (List<NamedEntry> group : byParent.values()) {
            Map<String, NamedEntry> match = matchRedumpGroup(group);
            if (match.size() == DiscIndex.TRACKS.length) {
                return match;
            }
        }
        return matchRedumpGroup(entries);
    }

    private static Map<String, NamedEntry> matchRedumpGroup(List<NamedEntry> group) {
        Map<String, NamedEntry> exact = new HashMap<>();
        Map<String, NamedEntry> lower = new HashMap<>();
        for (NamedEntry entry : group) {
            if (entry == null || entry.name == null) {
                continue;
            }
            for (Track track : DiscIndex.TRACKS) {
                if (track.name.equals(entry.name)) {
                    exact.putIfAbsent(track.name, entry);
                } else if (track.name.equalsIgnoreCase(entry.name)) {
                    lower.putIfAbsent(track.name, entry);
                }
            }
        }
        Map<String, NamedEntry> out = new HashMap<>(lower);
        out.putAll(exact);
        return out;
    }

    private static Map<String, String> matchTrackEntries(List<NamedEntry> entries)
            throws IOException {
        Map<String, String> exact = new HashMap<>();
        Map<String, String> lower = new HashMap<>();
        if (entries != null) {
            for (NamedEntry entry : entries) {
                if (entry == null || entry.name == null || entry.id == null) {
                    continue;
                }
                for (Track track : DiscIndex.TRACKS) {
                    if (track.name.equals(entry.name)) {
                        if (exact.put(track.name, entry.id) != null) {
                            throw new IOException("Duplicate file " + track.name);
                        }
                    } else if (track.name.equalsIgnoreCase(entry.name)) {
                        lower.putIfAbsent(track.name, entry.id);
                    }
                }
            }
        }
        Map<String, String> resolved = new HashMap<>(lower);
        resolved.putAll(exact);
        return resolved;
    }

    private static File findPrimaryDiscFile(File dir) {
        if (!dir.isDirectory()) {
            return null;
        }
        File[] children = dir.listFiles();
        if (children == null) {
            return null;
        }
        List<File> cues = new ArrayList<>();
        List<File> images = new ArrayList<>();
        for (File child : children) {
            if (!child.isFile()) {
                continue;
            }
            String name = child.getName();
            if (isCueFile(name)) {
                cues.add(child);
            } else if (isSupportedSingleImage(name)) {
                images.add(child);
            }
        }
        if (!cues.isEmpty()) {
            cues.sort(Comparator.comparing(f -> f.getName().toLowerCase(Locale.ROOT)));
            for (File cue : cues) {
                if (DiscIndex.TRACKS[0].name.equalsIgnoreCase(cue.getName())) {
                    return cue;
                }
            }
            return cues.get(0);
        }
        if (!images.isEmpty()) {
            images.sort(Comparator.comparingInt((File f) -> singleImageRank(f.getName()))
                .thenComparing(f -> f.getName().toLowerCase(Locale.ROOT)));
            return images.get(0);
        }
        return null;
    }

    private static Map<String, File> indexDirectoryFiles(File dir) {
        Map<String, File> map = new HashMap<>();
        File[] children = dir.listFiles();
        if (children != null) {
            for (File child : children) {
                if (child.isFile()) {
                    map.put(child.getName().toLowerCase(Locale.ROOT), child);
                }
            }
        }
        return map;
    }

    private static int singleImageRank(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        for (int i = 0; i < SINGLE_IMAGE_EXTENSIONS.length; i++) {
            if (lower.endsWith(SINGLE_IMAGE_EXTENSIONS[i])) {
                return i;
            }
        }
        return -1;
    }

    private static String singleImageFormat(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        if (lower.endsWith(".iso")) {
            return "ISO";
        }
        if (lower.endsWith(".img")) {
            return "IMG";
        }
        if (lower.endsWith(".bfs")) {
            return "BFS";
        }
        return "BIN";
    }

    private static String safeCueLeafName(String rawRef) {
        if (rawRef == null) {
            return null;
        }
        String normalized = rawRef.trim().replace('\\', '/');
        if (normalized.isEmpty() || normalized.indexOf('\0') >= 0) {
            return null;
        }
        if (normalized.length() >= 2 && Character.isLetter(normalized.charAt(0))
            && normalized.charAt(1) == ':') {
            return null;
        }
        String[] parts = normalized.split("/");
        for (String part : parts) {
            if ("..".equals(part)) {
                return null;
            }
        }
        String leaf = parts[parts.length - 1].trim();
        if (leaf.isEmpty() || ".".equals(leaf) || "..".equals(leaf)) {
            return null;
        }
        return leaf;
    }

    private static String safeLeafName(String rawName) throws IOException {
        String leaf = safeCueLeafName(rawName);
        if (leaf == null) {
            throw new IOException("Invalid filename: " + rawName);
        }
        return leaf;
    }

    private static void ensureInsideDirectory(File target, File rootCanonical, String rawName)
            throws IOException {
        String rootPath = rootCanonical.getPath();
        String targetPath = target.getPath();
        String prefix = rootPath.endsWith(File.separator) ? rootPath : rootPath + File.separator;
        if (!targetPath.startsWith(prefix)) {
            throw new IOException("Rejected unsafe path in zip archive: " + rawName);
        }
    }

    private static byte[] readBoundedBytes(InputStream input, int maxBytes, String label)
            throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[8192];
        int total = 0;
        int n;
        while ((n = input.read(buffer)) != -1) {
            total += n;
            if (total > maxBytes) {
                throw new IOException("File is too large: " + label);
            }
            out.write(buffer, 0, n);
        }
        return out.toByteArray();
    }

    private static int countDepth(String parentRel) {
        if (parentRel == null || parentRel.isEmpty()) {
            return 0;
        }
        int depth = 1;
        for (int i = 0; i < parentRel.length(); i++) {
            if (parentRel.charAt(i) == '/') {
                depth++;
            }
        }
        return depth;
    }

    private static IOException keepFirst(IOException existing, IOException next) {
        return existing != null ? existing : next;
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
