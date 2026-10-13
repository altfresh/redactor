package org.redactor;

import org.libsdl.app.SDLActivity;

public class RedactorActivity extends SDLActivity {

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL3",
            "SDL3_ttf",
            "SDL3_image",
            "redactor"
        };
    }

    @Override
    protected String getMainFunction() {
        return "SDL_main";
    }
}
