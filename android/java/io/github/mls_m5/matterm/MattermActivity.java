package io.github.mls_m5.matterm;

import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.view.WindowInsets;

import org.libsdl.app.SDLActivity;

// SDL's activity runs libmain.so's SDL_main; matterm's C++ does the rest.
public class MattermActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL2", "ssh", "main"};
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // From Android 15 an app draws under the status bar, the navigation bar and the keyboard,
        // and adjustResize no longer shrinks the window. The layout is padded by what they cover
        // instead: SDL's surface gets smaller, SDL reports the new size, and the terminal and its
        // row of extra keys stay above the keyboard. (Before Android 11 adjustResize still works.)
        if (Build.VERSION.SDK_INT >= 30 && mLayout != null) {
            mLayout.setOnApplyWindowInsetsListener((view, insets) -> {
                Insets covered = insets.getInsets(WindowInsets.Type.systemBars()
                                                  | WindowInsets.Type.displayCutout()
                                                  | WindowInsets.Type.ime());
                view.setPadding(covered.left, covered.top, covered.right, covered.bottom);
                return WindowInsets.CONSUMED;
            });
            mLayout.requestApplyInsets();
        }
    }
}
