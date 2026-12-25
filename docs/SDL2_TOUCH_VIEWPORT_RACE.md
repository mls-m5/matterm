# SDL2: finger positions rescaled by the viewport of the moment

Found 2026-12-25 while chasing a scroll on the Android app that jumped back and forth when
dragged slowly. Fixed in matterm by `keepFingerPosition` in `app/support/terminalwindow.cpp`.

## Symptom

A slow drag in the terminal on a phone made the view jump forward and back by several rows. Fast
drags looked mostly fine. It started at the same time as the row of extra keys at the bottom of the
screen.

The app's scroll record (palette: *Record scrolling*, format in `src/frontend/scrollrecord.h`)
showed finger positions that were now and then wrong:

- about one in eight `SDL_FINGERMOTION` events had `tfinger.y` exactly **1.1268 times** too large
  (1528 / 1356: the window is 1528 pixels high, the area above the extra keys 1356);
- a few had `tfinger.y` exactly `0` or `1`;
- the ones in between were right.

## How it was narrowed down

Each step added something to the scroll record and was tried on the phone:

1. Device and finger ids: all events came from the same touch screen and finger, so they were not
   synthetic mouse touches (`SDL_HINT_MOUSE_TOUCH_EVENTS` and `SDL_HINT_TOUCH_MOUSE_EVENTS` were off
   anyway).
2. The window size and every `SDL_WINDOWEVENT_SIZE_CHANGED`: the window never changed size.
3. Android's own `MotionEvent` (`getY`, `getRawY`, the view's height and place), recorded in a
   subclass of SDL's `SDLSurface`: always right. No jumps, no zeros.
4. The value handed to `SDLActivity.onNativeTouch`: right too.

So the value was right going into SDL and wrong coming out of `SDL_PollEvent`.

## Cause

`SDL_CreateRenderer` installs an event watch, `SDL_RendererEventWatch` in
`src/render/SDL_render.c`. For `SDL_FINGERDOWN`, `SDL_FINGERUP` and `SDL_FINGERMOTION` it maps
`tfinger.x` and `tfinger.y` into the renderer's **current viewport**:

```c
event->tfinger.y = (event->tfinger.y - normalized_viewport_y) / normalized_viewport_h;
```

It clamps positions outside the viewport to 0 or 1.

An event watch runs inside `SDL_PushEvent`, on the thread that pushes the event. On Android that
thread is the Java UI thread (`SDLSurface.onTouch` → `onNativeTouch` → `Android_OnTouch` →
`SDL_SendTouchMotion` → `SDL_PushEvent`). The application renders on its own thread. matterm sets
other viewports while it draws a frame: the terminal above the extra keys, the keys, notes. A finger
event that arrives while such a viewport is set is rescaled by it:

- by 1528/1356 while the terminal area is the viewport;
- to 0 or 1 when the finger is outside a small viewport (a note, a key).

Nothing synchronises the watch with the render thread, so which events are hit is random. It is a
data race on the renderer's viewport.

Reproduced on a desktop with SDL 2.26.5, a dummy video driver and a software renderer. With the
viewport set to 0,0,720,1356 in a 720×1528 window, an event pushed with `y = 0.302` comes out of
`SDL_PollEvent` as `0.3403`.

## Fix in matterm

An event filter (`SDL_SetEventFilter`) runs before the event watches, on the same event. It copies
the finger's position into `tfinger.dx` and `tfinger.dy`, which the renderer's watch leaves alone
and matterm does not otherwise use. The touch handling reads the position from there:

```cpp
int SDLCALL keepFingerPosition(void *, SDL_Event *event) {
    if (event->type == SDL_FINGERDOWN || event->type == SDL_FINGERUP || event->type == SDL_FINGERMOTION) {
        event->tfinger.dx = event->tfinger.x;
        event->tfinger.dy = event->tfinger.y;
    }
    return 1;
}
```

The position is then relative to the whole window, which is what matterm wants: it maps fingers to
its own areas itself.

## Is it known upstream?

Partly.

- The viewport mapping of touch events came with SDL 2.0.7 ("Normalize touch events to the render
  viewport"). [Issue #2778](https://github.com/libsdl-org/SDL/issues/2778) reports a related problem:
  the events no longer match `SDL_GetTouchFinger`.
- The FIXME next to the mapping in `SDL_render.c` already says that events outside the viewport
  ought to be dropped rather than clamped, "but we can't do that from an event watcher".
- SDL3 removed the mapping. Events are no longer rewritten, and an application calls
  `SDL_ConvertEventToRenderCoordinates` itself
  ([commit dcd17f5](https://github.com/libsdl-org/SDL/commit/dcd17f547324a143d66d79e3b586577a7da558ed)).

No report was found about the threading side: the watch reading the viewport on a thread that is
not the render thread, while the application changes it. SDL3 does not have the problem; SDL2 does,
in every version since 2.0.7.

## Draft of an upstream report

> **SDL2: finger events are rescaled by the render viewport of the moment from the event's thread
> (race on Android)**
>
> `SDL_RendererEventWatch` maps `tfinger.x/y` into `renderer->viewport`. It runs in
> `SDL_PushEvent`, on the thread that sends the event. On Android that is the UI thread, while the
> application renders, and changes the viewport, on its own thread. An application that draws parts
> of a frame with other viewports gets some finger events scaled by a viewport it had set only for a
> moment, or clamped to 0 or 1.
>
> Seen on Android with SDL 2.30.9: a slow drag jumped, because about one motion event in eight had
> `y` scaled by window height / viewport height. Reproduced on desktop with SDL 2.26.5: set a
> viewport, push a finger event, reset the viewport, poll. The event comes out scaled.
>
> Workaround: an event filter runs before the watches, so it can save the position (we store it in
> `dx`/`dy`). SDL3 no longer rewrites the events, so this is SDL2-only. A fix could be to apply the
> mapping when the event is taken from the queue on the application's thread, or to document that
> touch coordinates in SDL2 depend on the viewport at the time of the event.
