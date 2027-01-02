package org.bof3.port;

import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

/** Android SAF document walker that detaches read-only fds for native disc import. */
final class SafPicker {
    private static final String[] TREE_COLS = {
        Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE
    };

    private static final class Entry {
        final String name, parentId;
        final int depth;
        final Uri uri;
        Entry(String name, String parentId, int depth, Uri uri) {
            this.name = name; this.parentId = parentId; this.depth = depth; this.uri = uri;
        }
    }

    private SafPicker() {}

    static NativeDisc.Status importTree(File filesDir, ContentResolver resolver, Uri tree,
                                        NativeDisc.Progress progress) throws IOException {
        List<Entry> found = new ArrayList<>();
        Set<String> visited = new HashSet<>();
        ArrayDeque<String[]> queue = new ArrayDeque<>();
        queue.add(new String[] {DocumentsContract.getTreeDocumentId(tree), "0"});
        while (!queue.isEmpty()) {
            String[] node = queue.removeFirst();
            int depth = Integer.parseInt(node[1]);
            Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, node[0]);
            try (Cursor c = resolver.query(children, TREE_COLS, null, null, null)) {
                if (c == null) {
                    if (depth == 0) throw new IOException("Cannot read the selected folder.");
                    continue;
                }
                while (c.moveToNext()) {
                    String name = c.getString(0), id = c.getString(1), mime = c.getString(2);
                    if (name == null || id == null) continue;
                    if (Document.MIME_TYPE_DIR.equals(mime)) {
                        if (depth < NativeDisc.MAX_SCAN_DEPTH && visited.add(id)) {
                            queue.add(new String[] {id, String.valueOf(depth + 1)});
                        }
                    } else if (NativeDisc.isCandidate(name)) {
                        Uri doc = DocumentsContract.buildDocumentUriUsingTree(tree, id);
                        found.add(new Entry(name, node[0], depth, doc));
                    }
                }
            } catch (RuntimeException e) {
                if (depth == 0) throw new IOException("Cannot read the selected folder.", e);
            }
        }
        return openAndImport(filesDir, resolver, found, progress);
    }

    static NativeDisc.Status importFiles(File filesDir, ContentResolver resolver, List<Uri> uris,
                                         NativeDisc.Progress progress) throws IOException {
        List<Entry> found = new ArrayList<>();
        for (Uri uri : uris) {
            String name = queryDisplayName(resolver, uri);
            if (name != null && !name.isEmpty()) found.add(new Entry(name, "", 0, uri));
        }
        return openAndImport(filesDir, resolver, found, progress);
    }

    static List<Uri> extractSelectedUris(Intent data) {
        List<Uri> out = new ArrayList<>();
        if (data == null) return out;
        ClipData clip = data.getClipData();
        if (clip != null) {
            for (int i = 0; i < clip.getItemCount(); i++) {
                Uri uri = clip.getItemAt(i).getUri();
                if (uri != null) out.add(uri);
            }
        } else if (data.getData() != null) {
            out.add(data.getData());
        }
        return out;
    }

    private static NativeDisc.Status openAndImport(File filesDir, ContentResolver resolver,
                                                   List<Entry> entries,
                                                   NativeDisc.Progress progress) throws IOException {
        if (entries.isEmpty()) throw new IOException("No supported disc files were found.");
        String[] names = new String[entries.size()];
        String[] parents = new String[entries.size()];
        int[] depths = new int[entries.size()];
        int[] fds = new int[entries.size()];
        int opened = 0;
        boolean handedOff = false;
        try {
            for (int i = 0; i < entries.size(); i++) {
                Entry e = entries.get(i);
                ParcelFileDescriptor pfd = resolver.openFileDescriptor(e.uri, "r");
                if (pfd == null) throw new IOException("Cannot open " + e.name);
                names[i] = e.name;
                parents[i] = e.parentId;
                depths[i] = e.depth;
                fds[i] = pfd.detachFd();
                opened++;
            }
            handedOff = true;
            return NativeDisc.importFds(filesDir, names, parents, depths, fds, progress);
        } finally {
            if (!handedOff) {
                for (int i = 0; i < opened; i++) {
                    try { ParcelFileDescriptor.adoptFd(fds[i]).close(); } catch (IOException ignored) {}
                }
            }
        }
    }

    private static String queryDisplayName(ContentResolver resolver, Uri uri) {
        try (Cursor c = resolver.query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0).trim();
        } catch (RuntimeException ignored) {}
        String last = uri.getLastPathSegment();
        if (last == null) return null;
        int sep = Math.max(last.lastIndexOf('/'), last.lastIndexOf(':'));
        String tail = sep >= 0 ? last.substring(sep + 1) : last;
        return tail.isEmpty() ? null : tail;
    }

    private static boolean isSaveFile(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.endsWith(".mcr") || lower.endsWith(".mcd") || lower.endsWith(".srm")
            || lower.endsWith(".b3s") || lower.endsWith(".bof3save");
    }

    private static String sanitizeModFileName(String raw) {
        if (raw == null) return null;
        String base = raw.trim().replace('\\', '/');
        int slash = base.lastIndexOf('/');
        if (slash >= 0) base = base.substring(slash + 1);
        if (base.isEmpty() || base.startsWith(".") || base.contains("..")) return null;
        String lower = base.toLowerCase(Locale.ROOT);
        if (!(lower.endsWith(".zip") || lower.endsWith(".pk4"))) return null;
        if (lower.startsWith("opening-60fps") || lower.startsWith("bof3-opening-60fps")) return null;
        return base;
    }

    static int exportSavesZip(File filesDir, ContentResolver resolver, Uri destUri) throws IOException {
        List<File> files = new ArrayList<>();
        collectSaveFiles(new File(filesDir, "saves"), files);
        collectSaveFiles(filesDir, files);
        if (files.isEmpty()) throw new IOException("No save files found to export.");
        try (OutputStream raw = resolver.openOutputStream(destUri)) {
            if (raw == null) throw new IOException("Cannot open the selected export file.");
            try (ZipOutputStream zip = new ZipOutputStream(raw)) {
                Set<String> seen = new HashSet<>();
                byte[] buf = new byte[16384];
                int exported = 0;
                for (File f : files) {
                    String entryName = f.getName();
                    if (!seen.add(entryName)) continue;
                    zip.putNextEntry(new ZipEntry(entryName));
                    try (FileInputStream in = new FileInputStream(f)) {
                        for (int n; (n = in.read(buf)) != -1;) zip.write(buf, 0, n);
                    }
                    zip.closeEntry();
                    exported++;
                }
                return exported;
            }
        }
    }

    private static void collectSaveFiles(File dir, List<File> out) {
        File[] list = dir.listFiles();
        if (list == null) return;
        Arrays.sort(list);
        for (File entry : list) {
            if (entry.isFile() && isSaveFile(entry.getName())) out.add(entry);
        }
    }

    private static void copyValidatedZipMod(InputStream in, File tmp, String safeName, byte[] buf)
            throws IOException {
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            byte[] magic = new byte[4];
            int headerRead = 0;
            while (headerRead < 4) {
                int r = in.read(magic, headerRead, 4 - headerRead);
                if (r == -1) break;
                headerRead += r;
            }
            if (headerRead < 4 || magic[0] != 'P' || magic[1] != 'K') {
                throw new IOException(safeName + " is not a valid ZIP/PK4 pack.");
            }
            out.write(magic, 0, headerRead);
            for (int n; (n = in.read(buf)) != -1;) out.write(buf, 0, n);
        }
    }

    private static boolean importSingleModPack(File modsDir, ContentResolver resolver, Uri uri,
                                               byte[] buf) throws IOException {
        String safeName = sanitizeModFileName(queryDisplayName(resolver, uri));
        if (safeName == null) return false;
        File tmp = new File(modsDir, "." + safeName + ".part");
        File dest = new File(modsDir, safeName);
        boolean ok = false;
        try (InputStream in = resolver.openInputStream(uri)) {
            if (in == null) throw new IOException("Cannot open " + safeName);
            copyValidatedZipMod(in, tmp, safeName, buf);
            if (dest.exists() && !dest.delete()) {
                throw new IOException("Could not replace existing " + safeName);
            }
            if (!tmp.renameTo(dest)) {
                throw new IOException("Could not finalize " + safeName);
            }
            ok = true;
            return true;
        } finally {
            if (!ok && tmp.exists()) tmp.delete();
        }
    }

    static int importModPacks(File filesDir, ContentResolver resolver, List<Uri> uris) throws IOException {
        File modsDir = new File(filesDir, "mods");
        if (!modsDir.isDirectory() && !modsDir.mkdirs()) {
            throw new IOException("Could not create mods directory.");
        }
        int imported = 0;
        byte[] buf = new byte[16384];
        for (Uri uri : uris) {
            if (importSingleModPack(modsDir, resolver, uri, buf)) imported++;
        }
        if (imported == 0) {
            throw new IOException("No valid .zip or .pk4 mod packs were selected.");
        }
        return imported;
    }
}
