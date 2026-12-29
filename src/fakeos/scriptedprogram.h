#pragma once

// Adapter that runs a fakeos::System as a ScriptedLink program. Header only, so
// the fakeos library itself does not depend on the transport layer.

#include "scriptedlink.h"
#include "system.h"

#include <cstdlib>
#include <deque>
#include <memory>
#include <string>

namespace fakeos {

class ScriptedProgram final : public ScriptedLink::Program {
public:
    // What the host reports from outside the link (a JavaScript WebSocket, the
    // page's editor or its commands). Queued: handled at the next tick, or
    // before the next typed input, never re-entering the link.
    enum class Event {
        ChatOpened,   // The chat connection opened.
        ChatLine,     // A text frame of the chat (data).
        ChatClosed,   // The chat connection closed.
        EditorSaved,  // `edit`: the visitor saved (data: the text).
        EditorClosed, // `edit`: the editor was closed (data: its text).
        EditorFailed, // `edit`: no editor could be shown (data: why).
        HostOutput,   // The running host command printed (data).
        HostExit,     // The running host command ended (data: the code).
        HostInput,    // It takes typed lines (data "1") or no longer ("0").
        HostLine,     // The host types a command line at the prompt (data).
    };

    explicit ScriptedProgram(Config config)
        : system_(std::move(config)) {}

    ScriptedLink::Reaction start() override {
        return convert(system_.start());
    }
    ScriptedLink::Reaction input(std::string_view bytes) override {
        // What the host reported first: a key typed right after a host command
        // exited is the shell's, not the ending command's.
        Reaction total = drain();
        Reaction r = system_.input(bytes);
        total.output += r.output;
        if (r.exitCode) {
            total.exitCode = r.exitCode;
        }
        return convert(std::move(total));
    }
    void resize(int columns, int rows) override {
        system_.resize(columns, rows);
    }
    ScriptedLink::Reaction tick(protocol::Time now) override {
        Reaction total = drain();
        Reaction r = system_.tick(now);
        total.output += r.output;
        if (r.exitCode) {
            total.exitCode = r.exitCode;
        }
        return convert(std::move(total));
    }
    std::optional<protocol::Time> nextDeadline() const override {
        if (!events_.empty()) {
            return protocol::Time{}; // Now.
        }
        return system_.nextDeadline();
    }
    void post(Event event, std::string data = {}) {
        events_.push_back({event, std::move(data)});
    }
    System &system() {
        return system_;
    }

private:
    static ScriptedLink::Reaction convert(Reaction reaction) {
        return {std::move(reaction.output), reaction.exitCode};
    }
    Reaction dispatch(Event event, const std::string &data) {
        switch (event) {
        case Event::ChatOpened:
            return system_.chatOpened();
        case Event::ChatLine:
            return system_.chatLine(data);
        case Event::ChatClosed:
            return system_.chatClosed();
        case Event::EditorSaved:
            return system_.editorSaved(data);
        case Event::EditorClosed:
            return system_.editorClosed(data);
        case Event::EditorFailed:
            return system_.editorFailed(data);
        case Event::HostOutput:
            return system_.hostOutput(data);
        case Event::HostExit:
            return system_.hostExit(std::atoi(data.c_str()));
        case Event::HostInput:
            return system_.hostInput(data == "1");
        case Event::HostLine:
            return system_.hostTypeLine(data);
        }
        return {};
    }
    Reaction drain() {
        Reaction total;
        while (!events_.empty()) {
            const auto queued = std::move(events_.front());
            events_.pop_front();
            Reaction r = dispatch(queued.event, queued.data);
            total.output += r.output;
            if (r.exitCode) {
                total.exitCode = r.exitCode;
            }
        }
        return total;
    }
    struct Queued {
        Event event;
        std::string data;
    };
    System system_;
    std::deque<Queued> events_;
};

} // namespace fakeos
