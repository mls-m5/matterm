#include "chatclient.h"

#include <algorithm>

namespace chat {
namespace {

std::u32string decodeLenient(const std::string &s) {
    std::u32string out;
    if (!decodeUtf8Strict(s, out)) {
        out.clear();
    }
    return out;
}

std::size_t commonPrefix(const std::u32string &a, const std::u32string &b) {
    std::size_t n = 0;
    while (n < a.size() && n < b.size() && a[n] == b[n]) {
        ++n;
    }
    return n;
}

// Characters to delete and then add to turn `shown` into `target`.
std::size_t stepsBetween(const std::u32string &shown,
                         const std::u32string &target) {
    const auto common = commonPrefix(shown, target);
    return (shown.size() - common) + (target.size() - common);
}

} // namespace

ChatClient::ChatClient(Config config)
    : config_(std::move(config))
    , name_(config_.name)
    , jitterState_(config_.jitterSeed ? config_.jitterSeed : 1) {}

Millis ChatClient::jittered(Millis interval) {
    jitterState_ = jitterState_ * 1664525u + 1013904223u;
    const int span = std::max(config_.jitterPercent, 0);
    const int pick =
        int((jitterState_ >> 16) % std::uint32_t(2 * span + 1)) - span;
    return std::max<Millis>(1, interval + interval * pick / 100);
}

void ChatClient::emitMessage(Bubble b) {
    addHistory(b);
    Event e;
    e.kind = Event::Kind::Message;
    e.bubble = std::move(b);
    push(std::move(e));
}

// Messages whose live text has caught up (all of them when `all`).
void ChatClient::releaseDelayed(Millis now, bool all) {
    while (!delayed_.empty() && (all || delayed_.front().releaseAt <= now)) {
        Delayed d = std::move(delayed_.front());
        delayed_.pop_front();
        typers_.erase(std::remove_if(typers_.begin(),
                                     typers_.end(),
                                     [&](const Typer &t) {
                                         return t.finalizing &&
                                                t.name == d.bubble.name;
                                     }),
                      typers_.end());
        emitMessage(std::move(d.bubble));
    }
}

// One step for every typer whose time has come: a character appears, or one
// is taken away (a backspace in the other client).
bool ChatClient::stepTypers(Millis now) {
    bool changed = false;
    for (auto &t : typers_) {
        int guard = 0;
        while (t.text != t.target && now >= t.nextAt && guard++ < 400) {
            std::u32string shown = decodeLenient(t.text);
            const std::u32string target = decodeLenient(t.target);
            const auto common = commonPrefix(shown, target);
            if (shown.size() > common) {
                shown.pop_back();
            }
            else {
                shown.push_back(target[shown.size()]);
            }
            t.text = encodeUtf8(shown);
            t.nextAt += jittered(t.interval);
            changed = true;
        }
        if (t.text == t.target) {
            t.nextAt = std::max(t.nextAt, now);
        }
    }
    return changed;
}

void ChatClient::setState(State s) {
    if (state_ == s) {
        return;
    }
    state_ = s;
    Event e;
    e.kind = Event::Kind::State;
    push(std::move(e));
}

void ChatClient::push(Event e) {
    if (events_.size() >= config_.maxEvents) {
        events_.erase(events_.begin());
    }
    events_.push_back(std::move(e));
}

std::vector<ChatClient::Event> ChatClient::takeEvents() {
    std::vector<Event> out;
    out.swap(events_);
    return out;
}

void ChatClient::addHistory(Bubble b) {
    history_.push_back(std::move(b));
    while (history_.size() > config_.maxHistory) {
        history_.pop_front();
    }
}

ChatClient::OwnState ChatClient::ownState() const noexcept {
    if (draft_.empty()) {
        return OwnState::Idle;
    }
    return state_ == State::Joined ? OwnState::DraftSent : OwnState::NotSent;
}

ChatClient::Out ChatClient::connect(Millis) {
    Out out;
    if (state_ == State::Off || state_ == State::Closed) {
        typers_.clear();
        users_.clear();
        pendingUsers_.clear();
        hidden_ = 0;
        online_ = 0;
        reason_.clear();
        badLines_ = 0;
        sentAny_ = false;
        sentDraft_.clear();
        lockSent_ = false;
        setState(State::Connecting);
    }
    return out;
}

ChatClient::Out ChatClient::opened(Millis) {
    Out out;
    if (state_ == State::Connecting) {
        setState(State::Hello);
        out.send.push_back("hello\t" + name_);
    }
    return out;
}

ChatClient::Out ChatClient::hello(const std::string &name, Millis) {
    Out out;
    if (state_ == State::NeedName && checkName(name) == NameError::None) {
        name_ = name;
        setState(State::Hello);
        out.send.push_back("hello\t" + name_);
    }
    return out;
}

ChatClient::Out ChatClient::rename(const std::string &name, Millis) {
    Out out;
    if (state_ == State::Joined && checkName(name) == NameError::None) {
        out.send.push_back("nick\t" + name);
    }
    return out;
}

ChatClient::Out ChatClient::leave(Millis now) {
    Out out;
    releaseDelayed(now, true);
    if (state_ != State::Off && state_ != State::Closed) {
        out.close = true;
        reason_ = "you left";
        setState(State::Closed);
        typers_.clear();
        users_.clear();
        hidden_ = 0;
        sentAny_ = false;
        lockSent_ = false;
    }
    return out;
}

ChatClient::Out ChatClient::closed(Millis now) {
    Out out;
    releaseDelayed(now, true);
    if (state_ != State::Closed && state_ != State::Off) {
        if (reason_.empty()) {
            reason_ = "the connection closed";
        }
        setState(State::Closed);
    }
    typers_.clear();
    users_.clear();
    hidden_ = 0;
    sentAny_ = false;
    lockSent_ = false;
    return out;
}

void ChatClient::flushDraft(Out &out, Millis now, bool force) {
    if (state_ != State::Joined || lockSent_) {
        return;
    }
    if (sentAny_ && draft_ == sentDraft_) {
        return;
    }
    if (!sentAny_ && draft_.empty()) {
        return;
    }
    if (!force && now - draftSentAt_ < config_.draftInterval) {
        return;
    }
    out.send.push_back("draft\t" + std::to_string(bubble_) + "\t" + draft_);
    sentDraft_ = draft_;
    sentAny_ = true;
    draftSentAt_ = now;
}

void ChatClient::startNextBubble() {
    ++bubble_;
    if (bubble_ > kMaxBubble) {
        bubble_ = 1;
    }
    lockSent_ = false;
    sentAny_ = false;
    sentDraft_.clear();
}

bool ChatClient::edit(const std::string &text, Millis now, Out &out) {
    if (!checkDraft(text).ok()) {
        return false;
    }
    if (text != draft_) {
        draft_ = text;
        editedAt_ = now;
        flushDraft(out, now, false);
    }
    return true;
}

ChatClient::Out ChatClient::submit(Millis now) {
    Out out;
    if (state_ == State::Joined && !lockSent_ && !trimSpaces(draft_).empty()) {
        flushDraft(out, now, true);
        out.send.push_back("lock\t" + std::to_string(bubble_));
        lockSent_ = true;
    }
    return out;
}

ChatClient::Out ChatClient::tick(Millis now) {
    Out out;
    if (stepTypers(now)) {
        typersChanged_ = true;
    }
    releaseDelayed(now, false);
    if (state_ != State::Joined) {
        return out;
    }
    if (!lockSent_ && !trimSpaces(draft_).empty() &&
        now - editedAt_ >= config_.idleLock) {
        return submit(now);
    }
    flushDraft(out, now, false);
    return out;
}

std::optional<Millis> ChatClient::nextDeadline() const {
    std::optional<Millis> best;
    auto consider = [&](Millis t) {
        if (!best || t < *best) {
            best = t;
        }
    };
    for (const auto &t : typers_) {
        if (t.text != t.target) {
            consider(t.nextAt);
        }
    }
    if (!delayed_.empty()) {
        consider(delayed_.front().releaseAt);
    }
    if (state_ != State::Joined || lockSent_) {
        return best;
    }
    if (!trimSpaces(draft_).empty()) {
        consider(editedAt_ + config_.idleLock);
    }
    if (!(sentAny_ ? draft_ == sentDraft_ : draft_.empty())) {
        consider(draftSentAt_ + config_.draftInterval);
    }
    return best;
}

bool ChatClient::isHidden(const std::string &name) const {
    if (hiddenNames_.empty()) {
        return false;
    }
    const std::string key = nameSkeleton(name);
    return std::any_of(
        hiddenNames_.begin(), hiddenNames_.end(), [&](const std::string &n) {
            return nameSkeleton(n) == key;
        });
}

bool ChatClient::hide(const std::string &name) {
    // A name the room would refuse (a reserved one) can still be typed here.
    if (name.size() < kMinNameChars || name.size() > kMaxNameChars ||
        nameSkeleton(name) == nameSkeleton(name_)) {
        return false;
    }
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    if (!isHidden(name)) {
        if (hiddenNames_.size() >= 64) {
            hiddenNames_.erase(hiddenNames_.begin());
        }
        hiddenNames_.push_back(name);
    }
    const auto before = typers_.size();
    typers_.erase(
        std::remove_if(typers_.begin(),
                       typers_.end(),
                       [&](const Typer &t) { return isHidden(t.name); }),
        typers_.end());
    typersChanged_ = typersChanged_ || typers_.size() != before;
    delayed_.erase(std::remove_if(delayed_.begin(),
                                  delayed_.end(),
                                  [&](const Delayed &d) {
                                      return isHidden(d.bubble.name);
                                  }),
                   delayed_.end());
    return true;
}

bool ChatClient::unhide(const std::string &name) {
    const std::string key = nameSkeleton(name);
    const auto before = hiddenNames_.size();
    hiddenNames_.erase(std::remove_if(hiddenNames_.begin(),
                                      hiddenNames_.end(),
                                      [&](const std::string &n) {
                                          return nameSkeleton(n) == key;
                                      }),
                       hiddenNames_.end());
    return hiddenNames_.size() != before;
}

ChatClient::Out ChatClient::receive(std::string_view frame, Millis now) {
    Out out;
    if (state_ == State::Off || state_ == State::Closed) {
        return out;
    }
    const ServerParse parsed = parseServerLine(frame);
    if (parsed.error != ProtoError::None) {
        if (++badLines_ > config_.maxBadLines) {
            reason_ = "the server sent too much that was not understood";
            out.close = true;
            setState(State::Closed);
        }
        return out;
    }
    const ServerLine &l = parsed.line;
    // A rename reaches the others as a leave and, in the next line, a join:
    // a hidden person does not come back by taking another name.
    const bool afterHiddenLeft = hiddenLeft_;
    hiddenLeft_ = false;
    switch (l.kind) {
    case ServerLine::Kind::Welcome:
        name_ = l.name;
        break;
    case ServerLine::Kind::Users:
        for (const auto &n : l.names) {
            if (pendingUsers_.size() < config_.maxUsers) {
                pendingUsers_.push_back(n);
            }
        }
        break;
    case ServerLine::Kind::Hist: {
        if (isHidden(l.name)) {
            break;
        }
        Bubble b;
        b.serial = l.serial;
        b.name = l.name;
        b.text = l.text;
        b.at = now - Millis(l.age) * 1000;
        b.own = l.name == name_;
        addHistory(b);
        Event e;
        e.kind = Event::Kind::Message;
        e.bubble = b;
        push(std::move(e));
        break;
    }
    case ServerLine::Kind::Ready:
        if (state_ == State::Hello) {
            users_ = pendingUsers_;
            pendingUsers_.clear();
            setState(State::Joined);
            flushDraft(out, now, true); // Text typed while connecting.
        }
        break;
    case ServerLine::Kind::Draft:
        if (l.name != name_ && !isHidden(l.name)) {
            auto it =
                std::find_if(typers_.begin(),
                             typers_.end(),
                             [&](const Typer &t) { return t.name == l.name; });
            if (it == typers_.end() && typers_.size() < 16) {
                typers_.push_back({});
                typers_.back().name = l.name;
                typers_.back().nextAt = now;
                it = typers_.end() - 1;
            }
            if (it != typers_.end() && !it->finalizing) {
                Typer &t = *it;
                const bool idle = t.text == t.target;
                t.target = l.text;
                const auto steps = stepsBetween(decodeLenient(t.text),
                                                decodeLenient(t.target));
                if (steps > 0) {
                    // The new characters are spread over the time since the
                    // last snapshot, within the floor and ceiling, and never
                    // more than maxLag behind.
                    const Millis gap =
                        t.updatedAt < 0
                            ? 333
                            : std::max<Millis>(now - t.updatedAt, 1);
                    Millis interval = std::clamp<Millis>(gap / Millis(steps),
                                                         config_.minCharMs,
                                                         config_.maxCharMs);
                    if (interval * Millis(steps) > config_.maxLagMs) {
                        interval = std::max<Millis>(
                            1, config_.maxLagMs / Millis(steps));
                    }
                    t.interval = interval;
                    if (idle) {
                        t.nextAt = now;
                    }
                }
                t.updatedAt = now;
            }
        }
        break;
    case ServerLine::Kind::Gone:
        typers_.erase(std::remove_if(typers_.begin(),
                                     typers_.end(),
                                     [&](const Typer &t) {
                                         return t.name == l.name &&
                                                !t.finalizing;
                                     }),
                      typers_.end());
        break;
    case ServerLine::Kind::Typers:
        hidden_ = l.count;
        break;
    case ServerLine::Kind::Online:
        online_ = l.count;
        break;
    case ServerLine::Kind::Msg: {
        if (isHidden(l.name)) {
            break;
        }
        Bubble b;
        b.serial = l.serial;
        b.name = l.name;
        b.text = l.text;
        b.at = now;
        b.own = l.name == name_;
        // The live text of this person is finished quickly before the message
        // appears; messages keep their order, so later ones wait behind it.
        Millis releaseAt = now;
        const auto it =
            std::find_if(typers_.begin(), typers_.end(), [&](const Typer &t) {
                return t.name == l.name;
            });
        if (it != typers_.end()) {
            it->target = l.text;
            it->finalizing = true;
            const auto steps = stepsBetween(decodeLenient(it->text),
                                            decodeLenient(it->target));
            it->interval = config_.finalCharMs;
            if (it->text != it->target) {
                it->nextAt = std::max(it->nextAt, now);
            }
            releaseAt = now + Millis(steps) * config_.finalCharMs;
        }
        if (!delayed_.empty()) {
            releaseAt = std::max(releaseAt, delayed_.back().releaseAt);
        }
        if (releaseAt <= now && delayed_.empty()) {
            if (it != typers_.end()) {
                typers_.erase(it);
            }
            emitMessage(std::move(b));
        }
        else {
            delayed_.push_back({std::move(b), releaseAt});
        }
        break;
    }
    case ServerLine::Kind::Ack:
        if (l.bubble == bubble_ && state_ == State::Joined) {
            // The server posted `l.text`: take it off the start of the input
            // and keep what was typed meanwhile as the next bubble. If the
            // person edited inside the posted text, keep everything (a
            // duplicate is better than lost typing).
            std::string rest = draft_;
            const auto first = rest.find_first_not_of(' ');
            if (first != std::string::npos &&
                rest.compare(first, l.text.size(), l.text) == 0) {
                rest = rest.substr(first + l.text.size());
                const auto start = rest.find_first_not_of(' ');
                rest = start == std::string::npos ? std::string()
                                                  : rest.substr(start);
            }
            startNextBubble();
            draft_ = rest;
            editedAt_ = now;
            flushDraft(out, now, true);
        }
        break;
    case ServerLine::Kind::Join:
        if (std::find(users_.begin(), users_.end(), l.name) == users_.end() &&
            users_.size() < config_.maxUsers) {
            users_.push_back(l.name);
        }
        if (afterHiddenLeft && l.name != name_) {
            hide(l.name);
        }
        if (!isHidden(l.name)) {
            Event e;
            e.kind = Event::Kind::Join;
            e.name = l.name;
            push(std::move(e));
        }
        break;
    case ServerLine::Kind::Leave:
        users_.erase(std::remove(users_.begin(), users_.end(), l.name),
                     users_.end());
        typers_.erase(
            std::remove_if(typers_.begin(),
                           typers_.end(),
                           [&](const Typer &t) { return t.name == l.name; }),
            typers_.end());
        if (isHidden(l.name)) {
            hiddenLeft_ = true;
        }
        else {
            Event e;
            e.kind = Event::Kind::Leave;
            e.name = l.name;
            push(std::move(e));
        }
        break;
    case ServerLine::Kind::Hide: {
        delayed_.erase(std::remove_if(delayed_.begin(),
                                      delayed_.end(),
                                      [&](const Delayed &d) {
                                          return d.bubble.serial == l.serial;
                                      }),
                       delayed_.end());
        history_.erase(std::remove_if(history_.begin(),
                                      history_.end(),
                                      [&](const Bubble &b) {
                                          return b.serial == l.serial;
                                      }),
                       history_.end());
        Event e;
        e.kind = Event::Kind::Hide;
        e.serial = l.serial;
        push(std::move(e));
        break;
    }
    case ServerLine::Kind::Notice: {
        Event e;
        e.kind = Event::Kind::Notice;
        e.text = l.text;
        push(std::move(e));
        break;
    }
    case ServerLine::Kind::Error: {
        Event e;
        e.kind = Event::Kind::Error;
        e.code = l.code;
        e.text = l.text;
        push(std::move(e));
        if ((l.code == ErrorCode::NameTaken || l.code == ErrorCode::BadName) &&
            state_ == State::Hello) {
            setState(State::NeedName);
            Event n;
            n.kind = Event::Kind::NameTaken;
            push(std::move(n));
        }
        else if (l.code == ErrorCode::Banned || l.code == ErrorCode::Full) {
            reason_ = l.text;
            out.close = true;
            setState(State::Closed);
        }
        else if (l.code == ErrorCode::Rate && lockSent_) {
            // The room did not take the lock; try again after another pause.
            lockSent_ = false;
            editedAt_ = now;
        }
        break;
    }
    }
    return out;
}

} // namespace chat
