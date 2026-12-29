package org.bof3.port;

import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import org.libsdl.app.SDLActivity;

import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.util.ArrayList;

public final class Game extends SDLActivity {
    static final String PREFS_NAME = "bof3_launcher_prefs";
    static final String PREF_RENDERER = "renderer_mode";
    static final String EXTRA_OPEN_MENU = "org.bof3.port.OPEN_MENU";
    static final String EXTRA_RENDERER = "org.bof3.port.RENDERER";

    static final String EXTRA_DISC_URL = "org.bof3.port.DISC_URL";
    static final String EXTRA_VFS_URL = "org.bof3.port.VFS_URL";

    private Object backCallback;

    @Override protected String[] getLibraries() {
        return new String[] {"c++_shared", "SDL3", "bof3-enhanced"};
    }

    @Override protected String[] getArguments() {
        Intent intent = getIntent();
        String discUrl = intent.getStringExtra(EXTRA_DISC_URL);
        String vfsUrl = intent.getStringExtra(EXTRA_VFS_URL);
        ArrayList<String> args = new ArrayList<>();
        if (discUrl != null && !discUrl.isEmpty()) {
            args.add("--disc-url=" + discUrl);
        } else {
            args.add("--disc");
            String path = NativeDisc.primaryPath(getFilesDir());
            args.add(path == null ? "" : path);
        }
        if (vfsUrl != null && !vfsUrl.isEmpty()) args.add("--vfs-url=" + vfsUrl);
        args.add("--fullscreen");
        args.add("--renderer=" + resolveRenderer(intent));
        String menu = safeMenuTarget(intent);
        if (menu != null) {
            args.add("--open-menu");
            args.add(menu);
        }
        return args.toArray(new String[0]);
    }

    // SDL game threads use Android's TLS and connection pool. A rejected range never opens a body.
    private int streamGet(String url, String range, String match, ByteBuffer out, String[] headers)
            throws IOException {
        HttpURLConnection conn = (HttpURLConnection) new URL(url).openConnection();
        try {
            conn.setInstanceFollowRedirects(false);
            conn.setUseCaches(false);
            conn.setConnectTimeout(10000);
            conn.setReadTimeout(15000);
            conn.setRequestProperty("Accept-Encoding", "identity");
            if (!range.isEmpty()) conn.setRequestProperty("Range", range);
            if (!match.isEmpty()) conn.setRequestProperty("If-Match", match);
            int status = conn.getResponseCode();
            headers[0] = conn.getHeaderField("ETag");
            headers[1] = conn.getHeaderField("Content-Range");
            if (status != (range.isEmpty() ? 200 : 206)) return status;
            try (InputStream input = conn.getInputStream()) {
                byte[] buffer = new byte[16384];
                for (int n; (n = input.read(buffer)) != -1;) {
                    if (n > out.remaining()) throw new IOException("HTTP body exceeds limit");
                    out.put(buffer, 0, n);
                }
            }
            return status;
        } finally {
            conn.disconnect();
        }
    }

    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        registerBackGesture();
    }

    @Override protected void onDestroy() {
        unregisterBackGesture();
        super.onDestroy();
    }

    private String resolveRenderer(Intent intent) {
        String extra = intent != null ? intent.getStringExtra(EXTRA_RENDERER) : null;
        if (extra != null && !extra.trim().isEmpty()) return NativeDisc.sanitizeRenderer(extra);
        String stored = getSharedPreferences(PREFS_NAME, MODE_PRIVATE).getString(PREF_RENDERER, null);
        return stored != null ? NativeDisc.sanitizeRenderer(stored) : "auto";
    }

    private static String safeMenuTarget(Intent intent) {
        if (intent == null) return null;
        String raw = intent.getStringExtra(EXTRA_OPEN_MENU);
        return ("settings".equals(raw) || "mods".equals(raw) || "saves".equals(raw)) ? raw : null;
    }

    private void registerBackGesture() {
        if (Build.VERSION.SDK_INT < 33 || backCallback != null) return;
        try {
            OnBackInvokedCallback cb = () -> {
                SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
                SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
            };
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb);
            backCallback = cb;
        } catch (RuntimeException ignored) {
            backCallback = null;
        }
    }

    private void unregisterBackGesture() {
        if (Build.VERSION.SDK_INT < 33 || backCallback == null) return;
        try {
            getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback((OnBackInvokedCallback) backCallback);
        } catch (RuntimeException ignored) {
            // Ignore teardown errors if the window dispatcher is already gone.
        } finally {
            backCallback = null;
        }
    }
}
