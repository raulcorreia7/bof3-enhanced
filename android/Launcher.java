package org.bof3.port;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.IOException;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class Launcher extends Activity {
    private static final int PICK_FOLDER = 1;

    private ExecutorService imports;
    private TextView status;
    private Button select;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (Disc.cue(getFilesDir()).isFile()) {
            play();
            return;
        }
        imports = Executors.newSingleThreadExecutor();

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setGravity(Gravity.CENTER);
        int padding = (int) (24 * getResources().getDisplayMetrics().density);
        layout.setPadding(padding, padding, padding, padding);

        TextView title = new TextView(this);
        title.setText(getApplicationInfo().loadLabel(getPackageManager()));
        title.setTextSize(26);
        layout.addView(title);

        status = new TextView(this);
        status.setText("Select the folder with the US Redump CUE and both BIN tracks.\n"
            + "This edition will verify and copy 480 MB to its private storage.");
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, padding, 0, padding);
        layout.addView(status);

        select = new Button(this);
        select.setText("Choose disc folder");
        select.setOnClickListener(v -> startActivityForResult(
            new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).putExtra(Intent.EXTRA_LOCAL_ONLY, true),
            PICK_FOLDER));
        layout.addView(select);
        setContentView(layout);
    }

    private void play() {
        startActivity(new Intent(this, Game.class));
        finish();
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_FOLDER || result != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        Uri tree = data.getData();
        select.setEnabled(false);
        status.setText("Copying and verifying the disc…");
        imports.execute(() -> {
            try {
                if (!Disc.cue(getFilesDir()).isFile()) importFolder(tree);
                runOnUiThread(() -> {
                    if (!isDestroyed() && !isFinishing()) play();
                });
            } catch (IOException | RuntimeException e) {
                runOnUiThread(() -> {
                    status.setText("Could not import the disc. " + e.getMessage());
                    select.setEnabled(true);
                });
            }
        });
    }

    @Override protected void onDestroy() {
        if (imports != null) {
            imports.shutdownNow();
            imports = null;
        }
        super.onDestroy();
    }

    private void importFolder(Uri tree) throws IOException {
        ContentResolver resolver = getContentResolver();
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree,
            DocumentsContract.getTreeDocumentId(tree));
        String[] columns = {Document.COLUMN_DISPLAY_NAME, Document.COLUMN_DOCUMENT_ID};
        Map<String, Uri> found = new HashMap<>();
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            if (cursor == null) throw new IOException("Cannot read the selected folder.");
            while (cursor.moveToNext()) {
                for (Disc.Track track : DiscIndex.TRACKS) {
                    if (!track.name.equals(cursor.getString(0))) continue;
                    Uri uri = DocumentsContract.buildDocumentUriUsingTree(tree, cursor.getString(1));
                    if (found.put(track.name, uri) != null) {
                        throw new IOException("Duplicate file " + track.name);
                    }
                }
            }
        }
        Disc.install(getFilesDir(), name -> {
            Uri file = found.get(name);
            if (file == null) throw new IOException("Missing " + name);
            return resolver.openInputStream(file);
        });
    }
}
