package io.github.mls_m5.matterm;

import org.libsdl.app.SDLActivity;

// SDL's activity runs libmain.so's SDL_main; matterm's C++ does the rest.
public class MattermActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL2", "main"};
    }
}
