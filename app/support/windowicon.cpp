#include "windowicon.h"

#include <SDL.h>

#ifdef MATTERM_HAS_ICON
#include "matterm_icon.h"
#endif

void setApplicationIcon(SDL_Window *window) {
#ifdef MATTERM_HAS_ICON
    if (!window) {
        return;
    }
    // SDL copies the pixels; the surface only borrows them meanwhile.
    SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<unsigned char *>(matterm_icon::rgba),
                                                           matterm_icon::size,
                                                           matterm_icon::size,
                                                           32,
                                                           matterm_icon::size * 4,
                                                           SDL_PIXELFORMAT_RGBA32);
    if (icon) {
        SDL_SetWindowIcon(window, icon);
        SDL_FreeSurface(icon);
    }
#else
    (void)window;
#endif
}
