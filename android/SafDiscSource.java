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
    private SafDiscSource() {
    }

    static void installFromTree(File filesDir, ContentResolver resolver, Uri tree,
                                Disc.Progress progress) throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(
            tree, DocumentsContract.getTreeDocumentId(tree));
        String[] columns = {Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID};
        Map<String, Uri> exact = new HashMap<>();
        Map<String, Uri> lower = new HashMap<>();
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            if (cursor == null) {
                throw new IOException("Cannot read the selected folder.");
            }
            while (cursor.moveToNext()) {
                String name = cursor.getString(0);
                if (name == null) {
                    continue;
                }
                Uri uri = DocumentsContract.buildDocumentUriUsingTree(tree, cursor.getString(1));
                recordTrackMatch(name, uri, exact, lower);
            }
        }
        installMapped(filesDir, resolver, exact, lower, progress);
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
        installMapped(filesDir, resolver, exact, lower, progress);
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

    private static void installMapped(File filesDir, ContentResolver resolver,
                                      Map<String, Uri> exact, Map<String, Uri> lower,
                                      Disc.Progress progress) throws IOException {
        Disc.install(filesDir, name -> {
            Uri uri = exact.containsKey(name) ? exact.get(name) : lower.get(name);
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
