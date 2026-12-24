#pragma once

struct SDL_Window;

// matterm's icon (tools/icon/matterm-icon.py) on a window: the title bar, the task bar and Alt+Tab
// where the window system takes it from the window. A build without Python has none; then nothing.
void setApplicationIcon(SDL_Window *window);
