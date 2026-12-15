package org.bof3.port;

import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.os.Build;
import android.util.Log;
import org.libsdl.app.SDLActivity;

import java.io.IOException;
import java.io.InputStream;

public final class Game extends SDLActivity {
    @Override protected String[] getLibraries() {
        return new String[] {"SDL3", "bof3-enhanced"};
    }

    @Override protected String[] getArguments() {
        String cue = Disc.cue(getFilesDir()).getAbsolutePath();
        AssetManager assets = getAssets();
        try {
            PackInstaller.syncAll(getFilesDir(), packageStamp(), new PackInstaller.AssetSource() {
                @Override public String[] list(String directory) throws IOException {
                    return assets.list(directory);
                }

                @Override public InputStream open(String assetPath) throws IOException {
                    return assets.open(assetPath);
                }
            });
        } catch (IOException e) {
            Log.w("BoF3", "Could not extract bundled packs", e);
        }
        return new String[] {"--disc", cue, "--fullscreen"};
    }

    @SuppressWarnings("deprecation")
    private String packageStamp() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            long versionCode = Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode() : info.versionCode;
            return versionCode + ":" + info.lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            return "";
        }
    }
}
