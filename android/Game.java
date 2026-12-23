package org.bof3.port;

import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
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
        String disc = Disc.primaryDisc(getFilesDir()).getAbsolutePath();
        String renderer = resolveRendererArg(getIntent());
        String menu = safeMenuTarget(getIntent());
        if (menu != null) {
            return new String[] {
                "--disc", disc, "--fullscreen", "--renderer=" + renderer, "--open-menu", menu
            };
        }
        return new String[] {"--disc", disc, "--fullscreen", "--renderer=" + renderer};
    }

    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        applyImmersiveCutout();
        registerBackGesture();
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveCutout();
        }
    }

    @Override protected void onDestroy() {
        unregisterBackGesture();
        super.onDestroy();
    }

    private String resolveRendererArg(Intent intent) {
        String extra = intent != null ? intent.getStringExtra(EXTRA_RENDERER) : null;
        if (extra != null && !extra.trim().isEmpty()) {
            return Disc.sanitizeRendererMode(extra);
        }
        String stored = getSharedPreferences(PREFS_NAME, MODE_PRIVATE)
            .getString(PREF_RENDERER, null);
        return stored != null ? Disc.sanitizeRendererMode(stored) : "vulkan";
    }

    private static String safeMenuTarget(Intent intent) {
        if (intent == null) {
            return null;
        }
        String raw = intent.getStringExtra(EXTRA_OPEN_MENU);
        if ("settings".equals(raw) || "mods".equals(raw) || "saves".equals(raw)) {
            return raw;
        }
        return null;
    }

    private void applyImmersiveCutout() {
        Window window = getWindow();
        if (window == null) {
            return;
        }
        WindowManager.LayoutParams params = window.getAttributes();
        if (Build.VERSION.SDK_INT >= 30) {
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            window.setAttributes(params);
            window.setDecorFitsSystemWindows(false);
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.systemBars());
                controller.setSystemBarsBehavior(
                    WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
            return;
        }
        if (Build.VERSION.SDK_INT >= 28) {
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(params);
        }
        View decor = window.getDecorView();
        decor.setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    private void registerBackGesture() {
        if (Build.VERSION.SDK_INT < 33 || backCallback != null) {
            return;
        }
        OnBackInvokedCallback callback = () -> {
            SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
            SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
        };
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
            OnBackInvokedDispatcher.PRIORITY_DEFAULT, callback);
        backCallback = callback;
    }

    private void unregisterBackGesture() {
        if (Build.VERSION.SDK_INT < 33 || backCallback == null) {
            return;
        }
        getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(
            (OnBackInvokedCallback) backCallback);
        backCallback = null;
    }
}
