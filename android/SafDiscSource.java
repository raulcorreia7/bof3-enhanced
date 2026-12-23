package org.bof3.port;

import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Resolves Redump US and custom disc layouts (.cue+.bin, .iso, .img, .bin, .bfs, .zip)
 * from Android Storage Access Framework selections.
 */
final class SafDiscSource {
    private static final String[] TREE_COLUMNS = {
        Document.COLUMN_DISPLAY_NAME,
        Document.COLUMN_DOCUMENT_ID,
        Document.COLUMN_MIME_TYPE,
    };

    private SafDiscSource() {
    }

    static Disc.Status installFromTree(File filesDir, ContentResolver resolver, Uri tree,
                                       Disc.Progress progress) throws IOException {
        String rootDocId = DocumentsContract.getTreeDocumentId(tree);
        List<Disc.TreeEntry> rootEntries = listChildren(resolver, tree, rootDocId, true);
        List<Disc.NamedEntry> scanned = Disc.scanTree(
            rootEntries, dirId -> listChildren(resolver, tree, dirId, false), Disc.MAX_SCAN_DEPTH);
        List<Disc.NamedEntry> candidates = new ArrayList<>();
        for (Disc.NamedEntry entry : scanned) {
            if (Disc.isDiscCandidate(entry.name)) {
                candidates.add(entry);
            }
        }
        return Disc.installUniversal(filesDir, candidates, docId -> {
            Uri uri = DocumentsContract.buildDocumentUriUsingTree(tree, docId);
            return resolver.openInputStream(uri);
        }, progress);
    }

    static Disc.Status installFromFiles(File filesDir, ContentResolver resolver, List<Uri> uris,
                                        Disc.Progress progress) throws IOException {
        List<Disc.NamedEntry> entries = new ArrayList<>();
        Map<String, Uri> uriMap = new HashMap<>();
        int index = 0;
        for (Uri uri : uris) {
            String name = queryDisplayName(resolver, uri);
            if (name == null || name.trim().isEmpty()) {
                name = fallbackNameFromUri(uri);
            }
            if (name == null || name.trim().isEmpty()) {
                continue;
            }
            String id = String.valueOf(index++);
            uriMap.put(id, uri);
            entries.add(new Disc.NamedEntry(name.trim(), id, "", 0));
        }
        return Disc.installUniversal(filesDir, entries, id -> {
            Uri uri = uriMap.get(id);
            if (uri == null) {
                throw new IOException("Selected file is no longer accessible.");
            }
            return resolver.openInputStream(uri);
        }, progress);
    }

    static List<Uri> extractSelectedUris(Intent data) {
        List<Uri> out = new ArrayList<>();
        if (data == null) {
            return out;
        }
        ClipData clip = data.getClipData();
        if (clip != null) {
            for (int i = 0; i < clip.getItemCount(); i++) {
                Uri uri = clip.getItemAt(i).getUri();
                if (uri != null) {
                    out.add(uri);
                }
            }
        } else if (data.getData() != null) {
            out.add(data.getData());
        }
        return out;
    }

    private static List<Disc.TreeEntry> listChildren(ContentResolver resolver, Uri tree,
                                                     String docId, boolean required)
            throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, docId);
        List<Disc.TreeEntry> out = new ArrayList<>();
        try (Cursor cursor = resolver.query(children, TREE_COLUMNS, null, null, null)) {
            if (cursor == null) {
                if (required) {
                    throw new IOException("Cannot read the selected folder.");
                }
                return out;
            }
            while (cursor.moveToNext()) {
                String name = cursor.getString(0);
                String id = cursor.getString(1);
                String mime = cursor.getString(2);
                if (name == null || id == null) {
                    continue;
                }
                boolean isDir = Document.MIME_TYPE_DIR.equals(mime);
                out.add(new Disc.TreeEntry(name, id, isDir));
            }
        } catch (RuntimeException e) {
            if (required) {
                throw new IOException("Cannot read the selected folder.", e);
            }
        }
        return out;
    }

    private static String queryDisplayName(ContentResolver resolver, Uri uri) {
        try (Cursor cursor = resolver.query(
            uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                return cursor.getString(0);
            }
        } catch (RuntimeException ignored) {
            return null;
        }
        return null;
    }

    private static String fallbackNameFromUri(Uri uri) {
        if (uri == null) {
            return null;
        }
        String last = uri.getLastPathSegment();
        if (last == null) {
            return null;
        }
        int slash = Math.max(last.lastIndexOf('/'), last.lastIndexOf(':'));
        String tail = slash >= 0 ? last.substring(slash + 1) : last;
        return tail.isEmpty() ? null : tail;
    }
}
