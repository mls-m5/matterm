#include "terminalwindow.h"

#include "cursorglide.h"
#include "inputencoder.h"
#include "keybar.h"
#include "palette.h"
#include "sdlbackend.h"
#include "sdlinput.h"
#include "terminalmodel.h"
#include "fling.h"
#include "touchgesture.h"
#include "vtparser.h"
#include "windowicon.h"
#include "windowsnap.h"

#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace frontend;
using MouseEvent = InputEncoder::MouseEvent;

namespace {
struct SdlRuntime {
    SdlRuntime() {
        if (SDL_Init(SDL_INIT_VIDEO) < 0) {
            throw std::runtime_error(SDL_GetError());
        }
        if (TTF_Init() < 0) {
            const std::string error = TTF_GetError();
            SDL_Quit();
            throw std::runtime_error(error);
        }
    }
    ~SdlRuntime() {
        TTF_Quit();
        SDL_Quit();
    }
};
} // namespace

int runTerminalWindow(const TerminalWindowConfig &config, TerminalWindowHost &host) {
    if (config.touchUi) {
        // Fingers are gestures (below); SDL must not also fake a mouse.
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    }
    SdlRuntime runtime;
    int fontSize = config.fontSize;
    const bool touchUi = config.touchUi;
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow(config.title.c_str(),
                         SDL_WINDOWPOS_CENTERED,
                         SDL_WINDOWPOS_CENTERED,
                         960,
                         640,
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI |
                             (config.hidden ? SDL_WINDOW_HIDDEN : 0)),
        SDL_DestroyWindow);
    if (!window) {
        throw std::runtime_error(SDL_GetError());
    }
    setApplicationIcon(window.get());
    // On a phone the size is in density-independent pixels (160 per inch),
    // so the text is as big on every screen.
    double pixelRatio = 1;
#ifdef __ANDROID__
    float dpi = 0;
    if (SDL_GetDisplayDPI(0, &dpi, nullptr, nullptr) == 0 && dpi > 0) {
        pixelRatio = double(dpi) / 160;
    }
#endif
    const auto devicePixels = [&] {
        return touchUi ? fontDevicePixels(fontSize, pixelRatio) : fontSize;
    };
    SdlBackend backend(*window, config.font, devicePixels(), config.hidden);
    backend.setReserveScrollbarStrip(true);

    // The terminal fills the window; with the touch interface the rows of extra
    // keys (src/frontend/keybar.h) take the bottom, each two text rows high.
    Keybar keybar;
    TerminalModel barModel0(11, 1, 0), barModel1(10, 1, 0);
    TerminalModel *barModels[Keybar::keyRows] = {&barModel0, &barModel1};
    // With the touch interface, scrolled up: a ↓ at the bottom right goes back to the newest
    // output (drawn as a small reversed terminal, so it shows without telling colours apart).
    TerminalModel downModel(5, 3, 0);
    VtParser downParser(downModel);
    downParser.feed("\x1b[?25l\x1b[7m\x1b[1;1H     \x1b[2;1H  ↓  \x1b[3;1H     \x1b[0m");
    VtParser barParser0(barModel0), barParser1(barModel1);
    VtParser *barParsers[Keybar::keyRows] = {&barParser0, &barParser1};
    struct Areas {
        PixelBox terminal, bar;
    };
    const auto areas = [&] {
        Areas out;
        int width = 0, height = 0;
        SDL_GetRendererOutputSize(
            SDL_GetRenderer(window.get()), &width, &height);
        out.terminal = {0, 0, std::max(width, 1), std::max(height, 1)};
        if (touchUi) {
            const int bar = std::min(height / 2,
                                     Keybar::keyRows * Keybar::rowHeight * backend.cellHeight());
            if (bar > 0) {
                out.terminal.h = height - bar;
                out.bar = {0, height - bar, width, bar};
            }
        }
        return out;
    };
    const auto terminalArea = [&] {
        const auto area = areas().terminal;
        backend.setViewport(area.x, area.y, area.w, area.h);
    };
    terminalArea();

    const Palette defaultPalette;
    Palette palette;
    std::string title = config.title;
    TerminalModel model(std::size_t(std::clamp(backend.columns(true), 1, 65535)),
                        std::size_t(std::clamp(backend.rows(), 1, 65535)),
                        1000);
    // The link the window's events go to (the host may change it at every tick).
    TerminalLink *attached = nullptr;
    VtEvents vtEvents;
    vtEvents.reply = [&](std::string_view bytes) {
        if (attached && host.answerQueries()) {
            attached->sendInput(bytes);
        }
    };
    vtEvents.title = [&](std::string_view value) {
        title = config.title + " | " + std::string(value);
    };
    vtEvents.palette = &palette;
    vtEvents.setPaletteColor = [&](std::size_t index, Rgb8 color) {
        palette.colors[index] = color;
    };
    vtEvents.resetPaletteColor = [&](std::optional<std::size_t> index) {
        if (index) {
            palette.colors[*index] = defaultPalette.colors[*index];
        }
        else {
            palette.colors = defaultPalette.colors;
        }
    };
    VtParser parser(model, std::move(vtEvents));

    bool quit = false;
    // A new link from the host gets the terminal's size and the window's events.
    const auto attach = [&] {
        TerminalLink *current = host.link();
        if (current == attached) {
            return;
        }
        attached = current;
        if (!attached) {
            return;
        }
        TerminalLink::Events events;
        events.output = [&](std::string_view bytes) { parser.feed(bytes); };
        events.exited = [&](int code, int) { host.exited(code); };
        events.closed = [&](std::string_view reason) { host.closed(reason); };
        attached->setEvents(std::move(events));
        attached->resize(int(model.columns()), int(model.rows()));
    };
    // The host's links outlive this function: their events must not reach the parser and the
    // model that go when it returns.
    struct LetGo {
        TerminalLink *&link;
        ~LetGo() {
            if (link) {
                link->setEvents({});
            }
        }
    } letGo{attached};

    auto fit = [&] {
        terminalArea();
        const int columns = std::clamp(backend.columns(true), 1, 65535);
        const int rows = std::clamp(backend.rows(), 1, 65535);
        if (model.columns() != std::size_t(columns) ||
            model.rows() != std::size_t(rows)) {
            model.resize(std::size_t(columns), std::size_t(rows));
            if (attached) {
                attached->resize(columns, rows);
            }
        }
    };
    // Where the ↓ button is (drawable pixels), or an empty box when it is not shown: with the touch
    // interface while the view is scrolled away from the newest output.
    const auto downButton = [&]() -> PixelBox {
        if (!config.touchUi || model.viewport().atTail()) {
            return {};
        }
        const auto area = areas().terminal;
        const int w = 5 * backend.cellWidth(), h = 3 * backend.cellHeight();
        const int margin = backend.cellWidth() / 2 + SdlBackend::scrollbarStrip();
        if (area.w < w + 2 * margin || area.h < h + 2 * margin) {
            return {};
        }
        return {area.x + area.w - w - margin, area.y + area.h - h - margin, w, h};
    };
    // The terminal, then the extra keys with a line between each.
    // The overlay being uncovered or covered (0 hidden .. 1 shown), and the last one shown: the
    // host keeps it while it covers itself up.
    const TerminalModel *lastOverlay = nullptr;
    double overlayOpen = 0;
    Uint64 overlayAt = SDL_GetTicks64();
    const auto draw = [&](const RenderFrame &frame) {
        const auto area = areas();
        backend.setViewport(
            area.terminal.x, area.terminal.y, area.terminal.w, area.terminal.h);
        backend.render(frame);
        if (const auto down = downButton(); !down.empty()) {
            backend.setViewport(down.x, down.y, down.w, down.h);
            auto button = downModel.frame(backend.cellHeight());
            button.palette = &defaultPalette;
            backend.render(button);
        }
        // The overlay (side menu, palette) uncovers itself from the left when it opens and covers
        // itself up when it closes, in about a sixth of a second.
        const Uint64 nowMs = SDL_GetTicks64();
        if (const TerminalModel *shown = host.overlay()) {
            lastOverlay = shown;
        }
        const double target = host.overlay() ? 1.0 : 0.0;
        const double stepAmount = double(nowMs - overlayAt) / 160.0;
        overlayAt = nowMs;
        overlayOpen = target > overlayOpen ? std::min(target, overlayOpen + stepAmount)
                                           : std::max(target, overlayOpen - stepAmount);
        const double eased = 1 - (1 - overlayOpen) * (1 - overlayOpen) * (1 - overlayOpen);
        if (const TerminalModel *overlay = overlayOpen > 0 ? lastOverlay : nullptr) {
            const int full = std::min(area.terminal.w,
                                      int(overlay->columns()) * backend.cellWidth() + backend.cellWidth() / 2);
            const int width = std::max(1, int(full * eased));
            backend.setViewport(area.terminal.x, area.terminal.y, width, area.terminal.h);
            auto menu = overlay->frame(backend.cellHeight());
            menu.palette = &defaultPalette;
            backend.render(menu);
            backend.drawRect({area.terminal.x + width, area.terminal.y, 2, area.terminal.h}, Rgb8{170, 170, 170});
        }
        if (!area.bar.empty()) {
            const int columns = std::max(1, area.bar.w / backend.cellWidth());
            const int band = area.bar.h / Keybar::keyRows;
            const Rgb8 line{128, 128, 128};
            for (int r = 0; r < Keybar::keyRows; ++r) {
                // The band of the row in the key colour, its one line of labels in the middle.
                const int top = area.bar.y + r * band;
                backend.drawRect({area.bar.x, top, area.bar.w, band}, defaultPalette.background);
                if (barModels[r]->columns() != std::size_t(columns)) {
                    barModels[r]->resize(std::size_t(columns), 1);
                }
                barParsers[r]->feed(keybar.drawing(r, columns));
                backend.setViewport(area.bar.x, top + (band - backend.cellHeight()) / 2, area.bar.w,
                                    std::min(band, backend.cellHeight()));
                auto keys = barModels[r]->frame(backend.cellHeight());
                keys.palette = &defaultPalette;
                backend.render(keys);
                backend.drawRect({area.bar.x, top, area.bar.w, 1}, line);
                const int count = int(Keybar::row(r).size());
                for (int i = 1; i < count && columns >= count; ++i) {
                    backend.drawRect({Keybar::keyStart(i, columns, count) * backend.cellWidth(),
                                      top + band / 5, 1, band - 2 * (band / 5)},
                                     line);
                }
            }
        }
        backend.present();
        terminalArea();
    };
    struct Screen final : TerminalScreen {
        VtParser &parser;
        TerminalModel &terminal;
        std::function<void()> drawNow;
        std::function<void()> attachNow;
        std::function<void()> pasteNow;
        std::function<void()> resetNow;
        Screen(VtParser &p, TerminalModel &m, std::function<void()> d, std::function<void()> a)
            : parser(p), terminal(m), drawNow(std::move(d)), attachNow(std::move(a)) {}
        void sync() override {
            attachNow();
        }
        void paste() override {
            if (pasteNow) {
                pasteNow();
            }
        }
        void reset() override {
            resetNow();
        }
        std::function<void(int)> zoomNow;
        void zoom(int steps) override {
            if (zoomNow) {
                zoomNow(steps);
            }
        }
        void print(std::string_view bytes) override {
            parser.feed(bytes);
        }
        int columns() const override {
            return int(terminal.columns());
        }
        int rows() const override {
            return int(terminal.rows());
        }
        const TerminalModel &model() const override {
            return terminal;
        }
        void draw() override {
            drawNow();
        }
    } screen(parser, model, [&] {
        auto frame = model.frame(backend.cellHeight());
        frame.palette = &palette;
        draw(frame);
    }, attach);
    screen.resetNow = [&] {
        parser.feed("\x1b" "c");
        model.reset();
        palette = defaultPalette;
        title = config.title;
    };
    host.start(screen);
    attach();
    if (config.hidden) {
        if (const auto code = host.smoke(screen)) {
            return *code;
        }
    }

    SDL_StartTextInput();
    bool dragging = false;
    std::optional<Selection> selection;
    std::string clipboardError;
    bool mouseCaptured = false;
    MouseEvent::Button heldButton = MouseEvent::Button::None;
    std::optional<std::pair<int, int>> lastMouseCell;
    bool skipText = false;
    const auto modes = [&]() -> const TerminalModes & {
        return parser.modes();
    };
    // A bigger or smaller font by `steps` (a pinch, the palette).
    const auto zoom = [&](int steps) {
        const int size = touchUi ? steppedFontSize(fontSize, steps) : std::clamp(fontSize + steps, 6, 128);
        if (size != fontSize) {
            const int old = fontSize;
            fontSize = size;
            try {
                backend.setPixelSize(devicePixels());
            }
            catch (const std::exception &) {
                fontSize = old; // The old font is kept.
            }
            fit();
        }
    };
    screen.zoomNow = zoom;
    Fling fling; // A scroll thrown with the finger goes on after it lifts.
    const auto seconds = [] { return double(SDL_GetTicks64()) / 1000; };
    const auto send = [&](const std::string &bytes) {
        if (bytes.empty()) {
            return;
        }
        if (host.input(bytes) || (attached && attached->sendInput(bytes))) {
            model.followTail();
        }
    };
    screen.pasteNow = [&] {
        std::unique_ptr<char, decltype(&SDL_free)> clipboard(SDL_GetClipboardText(), SDL_free);
        if (clipboard && SDL_strlen(clipboard.get()) <= 1024 * 1024) {
            send(InputEncoder::paste(clipboard.get(), parser.modes()));
        }
    };
    const auto mouseTracking = [&] {
        return modes().mouseTracking != TerminalModes::MouseTracking::Off;
    };
    const auto sendMouse = [&](MouseEvent::Type type,
                               MouseEvent::Button button,
                               int x,
                               int y,
                               bool clamp,
                               bool dedupe) {
        const auto cell = mouseCell(*window, backend, model, x, y, clamp);
        if (!cell) {
            return;
        }
        const auto first =
            model.firstRetainedRow() + model.viewport().firstRow();
        MouseEvent report;
        report.type = type;
        report.button = button;
        report.modifiers = modifiers(SDL_GetModState());
        report.column = int(cell->column);
        report.row = cell->row >= first ? int(cell->row - first) : 0;
        if (dedupe &&
            lastMouseCell == std::make_pair(report.column, report.row)) {
            return;
        }
        lastMouseCell = std::make_pair(report.column, report.row);
        const auto bytes = InputEncoder::mouse(report, modes());
        if (!bytes.empty() && attached) {
            attached->sendInput(bytes);
        }
    };
    CursorGlide::Config glideConfig;
    glideConfig.enabled = config.smoothCursor;
    CursorGlide cursorGlide(glideConfig);
    // Fingers (the touch interface): docs/tasks/touch-gestures.md has the
    // same gestures in the browser client.
    TouchGesture touch;
    double touchRows = 0; // Scrolled rows not sent yet as keys or wheel steps.
    std::optional<SDL_FingerID> barFinger, menuFinger, edgeFinger, downFinger;
    double edgeX = 0;
    int fingerX = 0, fingerY = 0; // Window units.
    // One finger dragged `rows` text rows (positive: down, like wheel up).
    const auto touchScroll = [&](double rows) {
        if (!mouseTracking() && !model.alternateScreen()) {
            model.scrollBy(rows);
            return;
        }
        touchRows += rows;
        const int steps = int(std::trunc(touchRows));
        touchRows -= steps;
        for (int i = 0; i < std::min(std::abs(steps), 20); ++i) {
            if (mouseTracking()) {
                sendMouse(MouseEvent::Type::Press,
                          steps > 0 ? MouseEvent::Button::WheelUp
                                    : MouseEvent::Button::WheelDown,
                          fingerX,
                          fingerY,
                          true,
                          false);
            }
            else {
                send(InputEncoder::key(steps > 0 ? InputEncoder::Key::Up
                                                 : InputEncoder::Key::Down,
                                       {},
                                       modes()));
            }
        }
    };
    const auto applyTouch =
        [&](const std::vector<TouchGesture::Action> &actions) {
            using Kind = TouchGesture::Kind;
            int windowHeight = 0, drawableHeight = 0;
            SDL_GetWindowSize(window.get(), nullptr, &windowHeight);
            SDL_GetRendererOutputSize(
                SDL_GetRenderer(window.get()), nullptr, &drawableHeight);
            const double rowsPerUnit =
                windowHeight > 0 && backend.cellHeight() > 0
                    ? double(drawableHeight) / windowHeight /
                          backend.cellHeight()
                    : 0;
            for (const auto &action : actions) {
                fingerX = int(action.x);
                fingerY = int(action.y);
                const auto cellHere = [&](bool clamp) {
                    return mouseCell(
                        *window, backend, model, fingerX, fingerY, clamp);
                };
                switch (action.kind) {
                case Kind::Scroll:
                    touchScroll(action.amount * rowsPerUnit);
                    fling.moved(action.amount * rowsPerUnit, seconds());
                    break;
                case Kind::Tap:
                    // A click for a program that has the mouse; always the
                    // keyboard back (it may have been put away).
                    selection.reset();
                    if (mouseTracking()) {
                        sendMouse(MouseEvent::Type::Press,
                                  MouseEvent::Button::Left,
                                  fingerX,
                                  fingerY,
                                  false,
                                  false);
                        sendMouse(MouseEvent::Type::Release,
                                  MouseEvent::Button::Left,
                                  fingerX,
                                  fingerY,
                                  true,
                                  false);
                    }
                    SDL_StartTextInput();
                    break;
                case Kind::LongPress:
                    // The word under the finger; dragging extends it.
                    if (!mouseTracking()) {
                        if (const auto cell = cellHere(false)) {
                            selectAt(selection, model, *cell, false, 2);
                        }
                    }
                    break;
                case Kind::SelectExtend:
                    if (selection && selection->valid(model)) {
                        if (const auto cell = cellHere(true)) {
                            selection->extend(model, *cell);
                        }
                    }
                    break;
                case Kind::SelectEnd:
                    // No keys to copy with on a phone: lifting the finger
                    // copies.
                    if (selection && selection->valid(model)) {
                        if (const auto text = selection->text(model)) {
                            SDL_SetClipboardText(text->c_str());
                        }
                    }
                    break;
                case Kind::Pinch: {
                    fling.stop();
                    zoom(int(action.amount));
                    break;
                }
                }
            }
        };
    // A finger on the row of extra keys presses the key it lifts from; any
    // other finger is a gesture. True when the event was a touch.
    const auto handleTouch = [&](const SDL_Event &event) {
        if ((event.type == SDL_MOUSEBUTTONDOWN ||
             event.type == SDL_MOUSEBUTTONUP) &&
            event.button.which == SDL_TOUCH_MOUSEID) {
            return true;
        }
        if (event.type == SDL_MOUSEMOTION &&
            event.motion.which == SDL_TOUCH_MOUSEID) {
            return true;
        }
        if (event.type != SDL_FINGERDOWN && event.type != SDL_FINGERMOTION &&
            event.type != SDL_FINGERUP) {
            return false;
        }
        int width = 0, height = 0;
        SDL_GetWindowSize(window.get(), &width, &height);
        const double x = double(event.tfinger.x) * width;
        const double y = double(event.tfinger.y) * height;
        const auto id = event.tfinger.fingerId;
        const auto now = SDL_GetTicks64();
        const auto area = areas();
        int drawableWidth = 0, drawableHeight = 0;
        SDL_GetRendererOutputSize(
            SDL_GetRenderer(window.get()), &drawableWidth, &drawableHeight);
        const double scaleX = width > 0 ? double(drawableWidth) / width : 1;
        const double scaleY = height > 0 ? double(drawableHeight) / height : 1;
        const bool onBar = !area.bar.empty() && y * scaleY >= area.bar.y;
        // The ↓ button: back to the newest output.
        if (const auto down = downButton(); !down.empty() && !host.overlay() && event.type == SDL_FINGERDOWN &&
                                            !touch.active() && !barFinger && x * scaleX >= down.x &&
                                            x * scaleX < down.x + down.w && y * scaleY >= down.y &&
                                            y * scaleY < down.y + down.h) {
            downFinger = id;
            fling.stop();
            return true;
        }
        if (downFinger && *downFinger == id) {
            if (event.type == SDL_FINGERUP) {
                downFinger.reset();
                model.followTail();
            }
            return true;
        }
        // The menu is open: a tap picks in it (or beside it, closing it); nothing else.
        if (host.overlay() && !onBar && !barFinger) {
            if (event.type == SDL_FINGERDOWN && !menuFinger) {
                menuFinger = id;
            }
            else if (event.type == SDL_FINGERUP && menuFinger && *menuFinger == id) {
                menuFinger.reset();
                const TerminalModel *overlay = host.overlay();
                const int column = int(x * scaleX) / std::max(1, backend.cellWidth());
                const int row = int(y * scaleY - area.terminal.y) / std::max(1, backend.cellHeight());
                if (overlay && column < int(overlay->columns())) {
                    host.overlayTap(column, row);
                }
                else {
                    host.overlayTap(-1, -1);
                }
            }
            return true;
        }
        // A swipe from the left edge opens the menu.
        if (event.type == SDL_FINGERDOWN && !onBar && x * scaleX < backend.cellWidth() * 2) {
            edgeFinger = id;
            edgeX = x * scaleX;
        }
        else if (event.type == SDL_FINGERMOTION && edgeFinger && *edgeFinger == id &&
                 x * scaleX - edgeX > backend.cellWidth() * 4) {
            edgeFinger.reset();
            applyTouch(touch.cancel());
            host.menu();
            return true;
        }
        else if (event.type == SDL_FINGERUP && edgeFinger && *edgeFinger == id) {
            edgeFinger.reset();
        }
        if (event.type == SDL_FINGERDOWN && onBar && !touch.active() &&
            !barFinger) {
            barFinger = id;
            return true;
        }
        if (barFinger && id == *barFinger) {
            if (event.type == SDL_FINGERUP) {
                barFinger.reset();
                const int columns =
                    std::max(1, area.bar.w / backend.cellWidth());
                const int band = std::max(1, area.bar.h / Keybar::keyRows);
                const auto key = Keybar::keyAt(int(y * scaleY - area.bar.y) / band,
                                               int(x * scaleX) / backend.cellWidth(), columns);
                if (onBar && key == Keybar::Key::Menu) {
                    host.menu();
                }
                else if (onBar && key == Keybar::Key::Palette) {
                    host.palette();
                    SDL_StartTextInput(); // Its filter is typed.
                }
                else if (onBar && key) {
                    send(keybar.press(*key, modes()));
                }
            }
            return true;
        }
        if (event.type == SDL_FINGERDOWN) {
            fling.stop(); // A touch catches a thrown scroll.
        }
        const bool lastFinger = event.type == SDL_FINGERUP && touch.active();
        applyTouch(event.type == SDL_FINGERDOWN ? touch.down(int(id), x, y, now)
                   : event.type == SDL_FINGERMOTION
                       ? touch.move(int(id), x, y, now)
                       : touch.up(int(id), now));
        if (lastFinger && !touch.active()) {
            fling.released(seconds()); // Still moving: the scroll goes on.
        }
        return true;
    };
    Uint64 lastFrame = SDL_GetTicks64();
    double flungAt = seconds(); // The last step of a thrown scroll.
    Uint64 snapDue = 0; // when to snap the window to whole cells
    while (!quit && host.running()) {
        skipText = false;
        fit();
        if (const auto held = touch.tick(SDL_GetTicks64()); !held.empty()) {
            applyTouch(held);
        }
        if (fling.active()) {
            const double now = seconds();
            touchScroll(fling.step(now - flungAt));
            flungAt = now;
        }
        else {
            flungAt = seconds();
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_KEYDOWN || event.type == SDL_TEXTINPUT) {
                fling.stop(); // Typing: the view follows the program, not a throw.
            }
            if (touchUi && handleTouch(event)) {
                continue;
            }
            if (event.type == SDL_QUIT) {
                quit = true;
            }
            else if (event.type == SDL_APP_WILLENTERBACKGROUND ||
                     event.type == SDL_APP_DIDENTERFOREGROUND) {
                host.appState(event.type == SDL_APP_DIDENTERFOREGROUND);
            }
            else if (event.type == SDL_RENDER_TARGETS_RESET ||
                     event.type == SDL_RENDER_DEVICE_RESET) {
                // The glyph textures are gone (a phone's app was paused).
                try {
                    backend.setPixelSize(devicePixels());
                }
                catch (const std::exception &) {
                }
            }
            else if (event.type == SDL_TEXTINPUT) {
                const auto mod = modifiers(SDL_GetModState());
                if (skipText) {
                    skipText = false;
                }
                else if (!mod.control) {
                    send(touchUi ? keybar.text(event.text.text)
                                 : InputEncoder::text(event.text.text, mod.alt));
                }
            }
            else if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
                     !downButton().empty() && [&] {
                         const auto down = downButton();
                         int width = 0, height = 0, drawableWidth = 0, drawableHeight = 0;
                         SDL_GetWindowSize(window.get(), &width, &height);
                         SDL_GetRendererOutputSize(SDL_GetRenderer(window.get()), &drawableWidth, &drawableHeight);
                         const int x = width > 0 ? event.button.x * drawableWidth / width : 0;
                         const int y = height > 0 ? event.button.y * drawableHeight / height : 0;
                         return x >= down.x && x < down.x + down.w && y >= down.y && y < down.y + down.h;
                     }()) {
                model.followTail(); // The ↓ button, clicked.
            }
            else if (host.overlay() && (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP ||
                                        event.type == SDL_MOUSEMOTION)) {
                // The menu is open: a click picks in it, or beside it to close it.
                if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT) {
                    int width = 0, height = 0, drawableWidth = 0, drawableHeight = 0;
                    SDL_GetWindowSize(window.get(), &width, &height);
                    SDL_GetRendererOutputSize(SDL_GetRenderer(window.get()), &drawableWidth, &drawableHeight);
                    const int x = width > 0 ? event.button.x * drawableWidth / width : 0;
                    const int y = height > 0 ? event.button.y * drawableHeight / height : 0;
                    const int column = x / std::max(1, backend.cellWidth());
                    const int row = y / std::max(1, backend.cellHeight());
                    if (column < int(host.overlay()->columns())) {
                        host.overlayTap(column, row);
                    }
                    else {
                        host.overlayTap(-1, -1);
                    }
                }
            }
            else if (event.type == SDL_MOUSEBUTTONDOWN && mouseTracking() &&
                     !modifiers(SDL_GetModState()).shift &&
                     mouseButton(event.button.button)) {
                mouseCaptured = true;
                heldButton = *mouseButton(event.button.button);
                lastMouseCell.reset();
                sendMouse(MouseEvent::Type::Press,
                          heldButton,
                          event.button.x,
                          event.button.y,
                          false,
                          false);
            }
            else if (event.type == SDL_MOUSEBUTTONUP && mouseCaptured &&
                     mouseButton(event.button.button)) {
                const auto button = *mouseButton(event.button.button);
                sendMouse(MouseEvent::Type::Release,
                          button,
                          event.button.x,
                          event.button.y,
                          true,
                          false);
                if (button == heldButton) {
                    mouseCaptured = false;
                    heldButton = MouseEvent::Button::None;
                }
            }
            else if (event.type == SDL_MOUSEMOTION && !dragging &&
                     mouseTracking() &&
                     (mouseCaptured || (modes().mouseTracking ==
                                            TerminalModes::MouseTracking::Any &&
                                        !modifiers(SDL_GetModState()).shift))) {
                sendMouse(MouseEvent::Type::Motion,
                          heldButton,
                          event.motion.x,
                          event.motion.y,
                          mouseCaptured,
                          true);
            }
            else if (event.type == SDL_MOUSEBUTTONDOWN &&
                     event.button.button == SDL_BUTTON_LEFT) {
                clipboardError.clear();
                const auto cell = mouseCell(*window,
                                            backend,
                                            model,
                                            event.button.x,
                                            event.button.y,
                                            false);
                const auto mod = modifiers(SDL_GetModState());
                dragging = cell.has_value();
                if (cell) {
                    selectAt(selection,
                             model,
                             *cell,
                             mod.shift,
                             event.button.clicks);
                }
                else {
                    selection.reset();
                }
            }
            else if ((event.type == SDL_MOUSEMOTION && dragging) ||
                     (event.type == SDL_MOUSEBUTTONUP &&
                      event.button.button == SDL_BUTTON_LEFT)) {
                const bool release = event.type == SDL_MOUSEBUTTONUP;
                if (dragging && selection && selection->valid(model)) {
                    const auto cell =
                        mouseCell(*window,
                                  backend,
                                  model,
                                  release ? event.button.x : event.motion.x,
                                  release ? event.button.y : event.motion.y,
                                  true);
                    if (cell) {
                        selection->extend(model, *cell);
                    }
                }
                if (release) {
                    dragging = false;
                }
            }
            else if (event.type == SDL_WINDOWEVENT &&
                     (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                      event.window.event == SDL_WINDOWEVENT_RESIZED)) {
                // No partial cell at the right or bottom edge; maximized, full
                // screen and tiled windows keep what the window manager gives.
                // Snapping while the window manager is still dragging the
                // edge makes the window jump back and forth (GNOME Shell), so
                // wait until the size has been quiet for a moment.
                snapDue = SDL_GetTicks64() + 150;
            }
            else if (event.type == SDL_WINDOWEVENT &&
                     (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST ||
                      event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)) {
                const bool gained =
                    event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED;
                if (!gained) {
                    applyTouch(touch.cancel());
                    barFinger.reset();
                    dragging = false;
                    mouseCaptured = false;
                    heldButton = MouseEvent::Button::None;
                }
                const auto report = InputEncoder::focus(gained, modes());
                if (!report.empty() && attached) {
                    attached->sendInput(report);
                }
            }
            else if (event.type == SDL_MOUSEWHEEL) {
                double amount = event.wheel.preciseY != 0
                                    ? double(event.wheel.preciseY)
                                    : event.wheel.y;
                if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
                    amount = -amount;
                }
                if (mouseTracking() && !modifiers(SDL_GetModState()).shift) {
                    int x = 0, y = 0;
                    SDL_GetMouseState(&x, &y);
                    const auto button = amount > 0
                                            ? MouseEvent::Button::WheelUp
                                            : MouseEvent::Button::WheelDown;
                    const int steps =
                        std::clamp(int(std::ceil(std::abs(amount))), 1, 10);
                    for (int i = 0; i < steps; ++i) {
                        sendMouse(
                            MouseEvent::Type::Press, button, x, y, true, false);
                    }
                }
                else if (model.alternateScreen()) {
                    const auto key = amount > 0 ? InputEncoder::Key::Up
                                                : InputEncoder::Key::Down;
                    for (int i = 0;
                         i <
                         int(std::ceil(std::min(10.0, std::abs(amount)) * 3));
                         ++i) {
                        send(InputEncoder::key(key, {}, modes()));
                    }
                }
                else {
                    model.scrollBy(amount * 3);
                }
            }
            else if (event.type == SDL_KEYDOWN) {
                const auto mod = modifiers(SDL_Keymod(event.key.keysym.mod));
                const auto key = event.key.keysym.sym;
                if (mod.control && mod.shift && key == SDLK_q) {
                    quit = true;
                }
                else if (mod.control && mod.shift && key == SDLK_m) {
                    host.menu();
                }
                else if (mod.control && mod.shift && key == SDLK_p) {
                    host.palette();
                }
                else if (mod.control && mod.shift && key == SDLK_v) {
                    if (!event.key.repeat) {
                        std::unique_ptr<char, decltype(&SDL_free)> clipboard(
                            SDL_GetClipboardText(), SDL_free);
                        if (clipboard &&
                            SDL_strlen(clipboard.get()) <= 1024 * 1024) {
                            send(InputEncoder::paste(clipboard.get(), modes()));
                        }
                    }
                }
                else if (mod.control && mod.shift && key == SDLK_c) {
                    if (!event.key.repeat && selection &&
                        selection->valid(model)) {
                        const auto text = selection->text(model);
                        clipboardError =
                            !text ? "copy failed: selection exceeds 1 MiB"
                            : SDL_SetClipboardText(text->c_str()) == 0
                                ? ""
                                : "clipboard copy failed";
                    }
                }
                else if (mod.control && mod.shift && key == SDLK_a) {
                    if (!event.key.repeat) {
                        selection = Selection::all(model);
                        dragging = false;
                    }
                }
                else if (mod.shift &&
                         (key == SDLK_PAGEUP || key == SDLK_PAGEDOWN)) {
                    model.scrollBy((key == SDLK_PAGEUP ? 1.0 : -1.0) *
                                   double(model.rows()));
                }
                else if (mod.control && mod.shift && key == SDLK_HOME) {
                    model.scrollToOldest();
                }
                else if (mod.control && mod.shift && key == SDLK_END) {
                    model.followTail();
                }
                else if (modes().applicationKeypad && keypadKey(key)) {
                    skipText = true;
                    send(InputEncoder::keypad(*keypadKey(key), mod, modes()));
                }
                else if (const auto encoded = special(key)) {
                    send(InputEncoder::key(
                        *encoded, touchUi ? keybar.take(mod) : mod, modes()));
                }
                else if (mod.control && key >= 0 && key <= 127) {
                    send(InputEncoder::control(char(key), mod.alt));
                }
            }
        }
        if (snapDue != 0 && SDL_GetTicks64() >= snapDue && !touchUi) {
            snapDue = 0;
            const auto flags = SDL_GetWindowFlags(window.get());
            if (!(flags &
                  (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP |
                   SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) {
                WindowSize current, drawable;
                SDL_GetWindowSize(
                    window.get(), &current.width, &current.height);
                SDL_GetRendererOutputSize(SDL_GetRenderer(window.get()),
                                          &drawable.width,
                                          &drawable.height);
                const auto snapped =
                    snappedWindowSize(current,
                                      drawable,
                                      backend.cellWidth(),
                                      backend.cellHeight(),
                                      SdlBackend::scrollbarStrip());
                if (!(snapped == current)) {
                    SDL_SetWindowSize(
                        window.get(), snapped.width, snapped.height);
                }
            }
        }
        if (quit) {
            break;
        }
        host.tick();
        attach();
        const auto now = SDL_GetTicks64();
        model.advanceViewport(double(now - lastFrame) / 1000);
        lastFrame = now;
        auto frame = model.frame(backend.cellHeight());
        frame.palette = &palette;
        if (selection) {
            if (selection->valid(model)) {
                selection->apply(model, frame);
            }
            else {
                selection.reset();
                dragging = false;
            }
        }
        frame.textBlinkVisible = (now / 500) % 2 == 0;
        // Before blink masking: the glide follows the true cell, not the blink.
        cursorGlide.update(frame.cursor.column,
                           frame.cursor.row,
                           frame.cursor.visible,
                           double(now) / 1000);
        cursorGlide.apply(frame.cursor);
        frame.cursor.focused =
            (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_INPUT_FOCUS) != 0;
        frame.cursor.visible = frame.cursor.visible &&
                               (!frame.cursor.focused || !frame.cursor.blink ||
                                (now / 500) % 2 == 0);
        std::string shown = title;
        if (!clipboardError.empty()) {
            shown += " | " + clipboardError;
        }
        SDL_SetWindowTitle(window.get(), shown.c_str());
        draw(frame);
        // Animations run at full rate; an idle prompt only needs a blink.
        if (!host.animating()) {
            SDL_Delay(8);
        }
    }
    SDL_StopTextInput();
    return host.exitCode();
}
