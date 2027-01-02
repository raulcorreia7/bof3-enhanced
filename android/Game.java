package org.bof3.port;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.view.KeyEvent;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;

import org.libsdl.app.SDLActivity;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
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
    private AndroidAudioFocus audioFocus;

    static native void nativeSetAudioFocusState(int state);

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
            AndroidHttpBridge.copyBody(conn.getInputStream(), out);
            return status;
        } finally {
            conn.disconnect();
        }
    }

    private int httpRequest(String method, String url, String userAgent, String contentType,
                            byte[] postBody, ByteBuffer out, String[] meta) throws IOException {
        return AndroidHttpBridge.request(method, url, userAgent, contentType, postBody, out, meta);
    }

    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        audioFocus = new AndroidAudioFocus(this);
        registerBackGesture();
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent != null) setIntent(intent);
    }

    @Override protected void onResume() {
        super.onResume();
        if (audioFocus != null) audioFocus.onResume();
    }

    @Override protected void onPause() {
        if (audioFocus != null) audioFocus.onPause();
        super.onPause();
    }

    @Override protected void onDestroy() {
        if (audioFocus != null) {
            audioFocus.release();
            audioFocus = null;
        }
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

final class AndroidHttpBridge {
    private AndroidHttpBridge() {}

    static int request(String method, String url, String userAgent, String contentType,
                       byte[] postBody, ByteBuffer out, String[] meta) throws IOException {
        HttpURLConnection conn = (HttpURLConnection) new URL(url).openConnection();
        try {
            conn.setRequestMethod(method);
            conn.setInstanceFollowRedirects(false);
            conn.setUseCaches(false);
            conn.setConnectTimeout(10000);
            conn.setReadTimeout(20000);
            conn.setRequestProperty("Accept-Encoding", "identity");
            if (userAgent != null && !userAgent.isEmpty()) conn.setRequestProperty("User-Agent", userAgent);
            if (url.startsWith("https://api.github.com/")) conn.setRequestProperty("Accept", "application/vnd.github+json");
            if (contentType != null && !contentType.isEmpty()) conn.setRequestProperty("Content-Type", contentType);
            if ("POST".equals(method) && postBody != null) {
                conn.setDoOutput(true);
                conn.setFixedLengthStreamingMode(postBody.length);
                try (OutputStream os = conn.getOutputStream()) { os.write(postBody); }
            }
            int status = conn.getResponseCode();
            if (meta != null && meta.length > 0) meta[0] = conn.getHeaderField("Location");
            if (status >= 300 && status < 400) return status;
            InputStream stream = status >= 400 ? conn.getErrorStream() : conn.getInputStream();
            if (stream != null) copyBody(stream, out);
            return status;
        } finally {
            conn.disconnect();
        }
    }

    static void copyBody(InputStream stream, ByteBuffer out) throws IOException {
        try (InputStream input = stream) {
            byte[] buffer = new byte[16384];
            for (int n; (n = input.read(buffer)) != -1;) {
                if (n > out.remaining()) throw new IOException("HTTP body exceeds limit");
                out.put(buffer, 0, n);
            }
        }
    }
}

final class AndroidAudioFocus {
    private static final int FOCUS_FULL = 0;
    private static final int FOCUS_DUCK = 1;
    private static final int FOCUS_PAUSE = 2;

    private final Context context;
    private final AudioManager audioManager;
    private AudioManager.OnAudioFocusChangeListener focusListener;
    private Object audioFocusRequest;
    private BroadcastReceiver noisyReceiver;
    private boolean noisyRegistered;

    AndroidAudioFocus(Context context) {
        this.context = context;
        this.audioManager = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
    }

    void onResume() {
        requestFocus();
        registerNoisyReceiver();
    }

    void onPause() {
        unregisterNoisyReceiver();
    }

    void release() {
        unregisterNoisyReceiver();
        abandonFocus();
    }

    private static void notifyState(int state) {
        try {
            Game.nativeSetAudioFocusState(state);
        } catch (UnsatisfiedLinkError ignored) {
            // Native library may not be loaded yet during early lifecycle callbacks.
        }
    }

    private void requestFocus() {
        if (audioManager == null) return;
        if (focusListener == null) {
            focusListener = change -> {
                if (change == AudioManager.AUDIOFOCUS_GAIN) notifyState(FOCUS_FULL);
                else if (change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK) notifyState(FOCUS_DUCK);
                else if (change == AudioManager.AUDIOFOCUS_LOSS
                        || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) notifyState(FOCUS_PAUSE);
            };
        }
        int result;
        if (Build.VERSION.SDK_INT >= 26) {
            if (audioFocusRequest == null) {
                AudioAttributes attrs = new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_GAME)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                        .build();
                audioFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                        .setAudioAttributes(attrs)
                        .setOnAudioFocusChangeListener(focusListener)
                        .build();
            }
            result = audioManager.requestAudioFocus((AudioFocusRequest) audioFocusRequest);
        } else {
            result = audioManager.requestAudioFocus(
                    focusListener, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN);
        }
        if (result == AudioManager.AUDIOFOCUS_REQUEST_GRANTED) notifyState(FOCUS_FULL);
    }

    private void abandonFocus() {
        if (audioManager == null || focusListener == null) return;
        if (Build.VERSION.SDK_INT >= 26 && audioFocusRequest != null) {
            audioManager.abandonAudioFocusRequest((AudioFocusRequest) audioFocusRequest);
        } else {
            audioManager.abandonAudioFocus(focusListener);
        }
    }

    private void registerNoisyReceiver() {
        if (noisyRegistered) return;
        if (noisyReceiver == null) {
            noisyReceiver = new BroadcastReceiver() {
                @Override public void onReceive(Context ctx, Intent intent) {
                    if (intent != null && AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                        notifyState(FOCUS_PAUSE);
                    }
                }
            };
        }
        IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
        if (Build.VERSION.SDK_INT >= 33) {
            context.registerReceiver(noisyReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
        } else {
            context.registerReceiver(noisyReceiver, filter);
        }
        noisyRegistered = true;
    }

    private void unregisterNoisyReceiver() {
        if (!noisyRegistered || noisyReceiver == null) return;
        try {
            context.unregisterReceiver(noisyReceiver);
        } catch (IllegalArgumentException ignored) {
            // Receiver was already unregistered by the system.
        } finally {
            noisyRegistered = false;
        }
    }
}
