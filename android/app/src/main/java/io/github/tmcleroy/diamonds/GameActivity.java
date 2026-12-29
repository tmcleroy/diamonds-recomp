// SPDX-License-Identifier: GPL-3.0-only
package io.github.tmcleroy.diamonds;

import org.libsdl.app.SDLActivity;

/** The game: libmain.so, on SDL. */
public class GameActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "main"};
    }
}
