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
 * Resolves pinned Redump US disc tracks from Android Storage Access Framework selections.
 */
final class SafDiscSource {
    private static final String[] TREE_COLUMNS = {
        Document.COLUMN_DISPLAY_NAME,
        Document.COLUMN_DOCUMENT_ID,
        Document.COLUMN_MIME_TYPE,
    };

    private SafDiscSource() {
    }

    static void installFromTree(File filesDir, ContentResolver resolver, Uri tree,
                                Disc.Progress progress) throws IOException {
        String rootDocId = DocumentsContract.getTreeDocumentId(tree);
        List<Disc.TreeEntry> rootEntries = listChildren(resolver, tree, rootDocId, true);
        Map<String, String> resolvedIds = Disc.resolveTreeDirectory(
            rootEntries, dirId -> listChildren(resolver, tree, dirId, false));
        Map<String, Uri> resolvedUris = new HashMap<>();
        for (Map.Entry<String, String> entry : resolvedIds.entrySet()) {
            resolvedUris.put(
                entry.getKey(), DocumentsContract.buildDocumentUriUsingTree(tree, entry.getValue()));
        }
        installResolved(filesDir, resolver, resolvedUris, progress);
    }

    static void installFromFiles(File filesDir, ContentResolver resolver, List<Uri> uris,
                                 Disc.Progress progress) throws IOException {
        Map<String, Uri> exact = new HashMap<>();
        Map<String, Uri> lower = new HashMap<>();
        for (Uri uri : uris) {
            String name = queryDisplayName(resolver, uri);
            if (name != null) {
                recordTrackMatch(name, uri, exact, lower);
            }
        }
        Map<String, Uri> resolved = new HashMap<>(lower);
        resolved.putAll(exact);
        installResolved(filesDir, resolver, resolved, progress);
    }

    static List<Uri> extractSelectedUris(Intent data) {
        List<Uri> out = new ArrayList<>();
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

    private static void recordTrackMatch(String name, Uri uri, Map<String, Uri> exact,
                                         Map<String, Uri> lower) throws IOException {
        for (Disc.Track track : DiscIndex.TRACKS) {
            if (track.name.equals(name)) {
                if (exact.put(track.name, uri) != null) {
                    throw new IOException("Duplicate file " + track.name);
                }
            } else if (track.name.equalsIgnoreCase(name)) {
                lower.putIfAbsent(track.name, uri);
            }
        }
    }

    private static void installResolved(File filesDir, ContentResolver resolver,
                                        Map<String, Uri> resolved, Disc.Progress progress)
            throws IOException {
        Disc.install(filesDir, name -> {
            Uri uri = resolved.get(name);
            if (uri == null) {
                throw new IOException("Missing " + name
                    + ". Make sure the CUE and both BIN tracks are selected.");
            }
            return resolver.openInputStream(uri);
        }, progress);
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
}
