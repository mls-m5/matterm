// `edit FILE`: the host's editor (World::editor; in the browser medit over the
// terminal's pane) on the file's text. The program holds the terminal while the
// editor is shown, writes what the visitor saves, and ends when the editor
// closes. What it draws is seen only where the editor does not cover it, or
// when there is none (it could not be loaded): then q, Escape or Ctrl+C leaves.

#include "programs.h"

#include <string>
#include <vector>

namespace fakeos {
namespace {

class EditProgram final : public Program {
public:
    EditProgram(std::string path, std::string keymap)
        : path_(std::move(path))
        , keymap_(std::move(keymap)) {}

    void begin(World &world, Time) override {
        text_ = std::move(world.programInput);
        world.programInput.clear();
        if (world.editor.available()) {
            open_ = true;
            world.editor.open(path_, text_, keymap_);
        }
        else {
            finish("edit: there is no editor here\n");
        }
    }

    void key(World &, const Key &key) override {
        using T = Key::Type;
        if (key.is(T::Escape) || key.isText("q") ||
            (key.is(T::Ctrl) && key.text == "c")) {
            finish(""); // The editor, if any, is closed by end().
        }
    }

    void external(World &world,
                  const std::string &kind,
                  std::string_view data,
                  Time) override {
        if (finished_) {
            return;
        }
        if (kind == "editor-saved") {
            save(world, data);
        }
        else if (kind == "editor-closed") {
            open_ = false;
            if (data != text_ || saved_) {
                save(world, data);
            }
            finish(error_.empty() ? std::string() : error_);
        }
        else if (kind == "editor-failed") {
            open_ = false;
            finish("edit: the editor could not be shown: " +
                   std::string(data) + "\n");
        }
    }

    void frame(World &world, Time, AsciiCanvas &canvas) override {
        const Rgb background = world.background;
        canvas.clear(background);
        const Rgb dim{150, 150, 150};
        const std::string lines[] = {
            "Editing " + path_,
            open_ ? "Ctrl+S saves, Ctrl+Q returns to the shell"
                  : "Press q to return to the shell",
        };
        const int top = std::max(0, canvas.rows() / 2 - 1);
        for (int i = 0; i < 2; ++i) {
            const int x = std::max(
                0, (canvas.columns() - int(lines[i].size())) / 2);
            canvas.text(x, top + i, lines[i], i == 0 ? Rgb{220, 220, 220} : dim,
                        background, i == 0);
        }
    }

    bool finished() const override {
        return finished_;
    }

    void end(World &world) override {
        if (open_) {
            open_ = false;
            world.editor.close();
        }
    }

    Time interval() const override {
        return Time(250); // Only the note; the editor draws itself.
    }

    std::string farewell() const override {
        return farewell_;
    }

private:
    void save(World &world, std::string_view data) {
        const auto e =
            world.fs.write(path_, std::string(data), world.user, world.unixNow());
        if (e == VirtualFs::Error::None) {
            text_ = std::string(data);
            saved_ = true;
            error_.clear();
        }
        else {
            error_ = "edit: cannot write '" + path_ + "': " +
                     VirtualFs::message(e) + "\n";
        }
    }

    void finish(std::string farewell) {
        finished_ = true;
        farewell_ = std::move(farewell);
    }

    std::string path_;
    std::string keymap_; // "vim" when opened as vim or vi.
    std::string text_;  // The file's text as last written (or read).
    std::string error_; // The last save failed: said when the editor closes.
    std::string farewell_;
    bool open_ = false;  // The host shows the editor.
    bool saved_ = false; // Something was written.
    bool finished_ = false;
};

} // namespace

std::unique_ptr<Program> makeEdit(const std::vector<std::string> &args) {
    return std::make_unique<EditProgram>(args.size() >= 2 ? args[1] : std::string(),
                                         args.size() >= 3 ? args[2] : std::string());
}

} // namespace fakeos
