package org.bof3.port;

import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import org.libsdl.app.SDLActivity;

public final class Game extends SDLActivity {
    static final String PREFS_NAME = "bof3_launcher_prefs";
    static final String PREF_RENDERER = "renderer_mode";
    static final String EXTRA_OPEN_MENU = "org.bof3.port.OPEN_MENU";
    static final String EXTRA_RENDERER = "org.bof3.port.RENDERER";

    private Object backCallback;

    @Override protected String[] getLibraries() {
        return new String[] {"c++_shared", "SDL3", "bof3-enhanced"};
    }

    @Override protected String[] getArguments() {
        String disc = NativeDisc.primaryPath(getFilesDir());
        if (disc == null) disc = "";
        String renderer = resolveRenderer(getIntent());
        String menu = safeMenuTarget(getIntent());
        if (menu != null) {
            return new String[] {"--disc", disc, "--fullscreen", "--renderer=" + renderer, "--open-menu", menu};
        }
        return new String[] {"--disc", disc, "--fullscreen", "--renderer=" + renderer};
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
