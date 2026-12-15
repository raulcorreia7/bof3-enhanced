package org.bof3.port;

import org.libsdl.app.SDLActivity;

public final class Game extends SDLActivity {
    @Override protected String[] getLibraries() {
        return new String[] {"SDL3", "bof3-enhanced"};
    }

    @Override protected String[] getArguments() {
        return new String[] {"--disc", Disc.cue(getFilesDir()).getAbsolutePath(), "--fullscreen"};
    }
}
