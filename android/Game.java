package org.bof3.port;

import android.util.AtomicFile;
import android.util.Log;
import android.view.KeyEvent;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.HashSet;
import java.util.Set;
import java.util.function.Predicate;

public final class Game extends SDLActivity {
    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (!enhanced() && event.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) {
                onBackPressed();
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    @Override public void onBackPressed() {
        if (!enhanced()) {
            super.onBackPressed();
            return;
        }
        SDLActivity.onNativeKeyDown(KeyEvent.KEYCODE_BACK);
        SDLActivity.onNativeKeyUp(KeyEvent.KEYCODE_BACK);
    }

    private boolean enhanced() {
        return getPackageName().endsWith(".enhanced");
    }

    @Override protected String[] getLibraries() {
        return new String[] {"SDL3", enhanced() ? "bof3-enhanced" : "bof3-classic"};
    }

    @Override protected String[] getArguments() {
        String cue = Disc.cue(getFilesDir()).getAbsolutePath();
        if (!enhanced()) return new String[] {cue, "--fullscreen"};
        try {
            installBundledPacks("languages", "languages", Game::isLanguagePack);
        } catch (IOException e) {
            Log.w("BoF3", "Could not extract bundled languages", e);
        }
        try {
            installBundledPacks("mods", "bundled-mods", Game::isModPack);
        } catch (IOException e) {
            Log.w("BoF3", "Could not extract bundled mods", e);
        }
        return new String[] {"--disc", cue, "--fullscreen"};
    }

    private static boolean isLanguagePack(String name) {
        return name.equals("languages.pk4");
    }

    private static boolean isModPack(String name) {
        return name.startsWith("bof3-") && name.endsWith(".pk4") && !isLanguagePack(name);
    }

    private void installBundledPacks(String assetDirectory, String localDirectory,
                                    Predicate<String> isPack) throws IOException {
        String[] assets = getAssets().list(assetDirectory);
        if (assets == null) return;
        Set<String> bundled = new HashSet<>();
        for (String name : assets) {
            if (isPack.test(name)) bundled.add(name);
        }

        File directory = new File(getFilesDir(), localDirectory);
        if (!directory.isDirectory()) {
            if (bundled.isEmpty()) return;
            if (!directory.mkdir()) throw new IOException("Cannot create " + directory);
        }
        for (String name : bundled) {
            copyPack(assetDirectory + "/" + name, new File(directory, name));
        }

        File[] installed = directory.listFiles();
        if (installed == null) throw new IOException("Cannot list " + directory);
        for (File file : installed) {
            if (file.isFile() && isPack.test(file.getName()) && !bundled.contains(file.getName())) {
                new AtomicFile(file).delete();
            }
        }
    }

    private void copyPack(String asset, File destination) throws IOException {
        AtomicFile file = new AtomicFile(destination);
        try (InputStream input = getAssets().open(asset)) {
            FileOutputStream output = file.startWrite();
            try {
                byte[] buffer = new byte[8192];
                int count;
                while ((count = input.read(buffer)) != -1) output.write(buffer, 0, count);
                file.finishWrite(output);
            } catch (IOException e) {
                file.failWrite(output);
                throw e;
            }
        }
    }
}
