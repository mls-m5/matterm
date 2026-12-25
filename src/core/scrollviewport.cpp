#include "scrollviewport.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
// Input that pauses this long counts as finished (snap-to-rows mode).
constexpr double kSnapDelaySeconds = 0.12;
} // namespace

void ScrollViewport::setGeometry(std::size_t retainedRows,
                                 std::size_t visibleRows) {
    retained_ = retainedRows;
    visible_ = visibleRows;
    clamp();
}

double ScrollViewport::maxOffset() const noexcept {
    return double(retained_ - std::min(retained_, visible_));
}

void ScrollViewport::clamp() noexcept {
    target_ = std::clamp(target_, 0.0, maxOffset());
    displayed_ = std::clamp(displayed_, 0.0, maxOffset());
}

void ScrollViewport::scrollBy(double rows) {
    if (!std::isfinite(rows)) {
        throw std::invalid_argument("Non-finite scroll distance");
    }
    if (rows != 0) {
        quiet_ = 0;
    }
    // Clamp the delta before adding, avoiding overflow for extreme inputs.
    target_ += std::clamp(rows, -target_, maxOffset() - target_);
    // A drag down and the same drag back up sum to zero only up to rounding;
    // a residue of 1e-16 rows would leave the view "scrolled" (no live cursor,
    // a scrollbar) for good. Positions that close to an end are that end.
    constexpr double kSnapRows = 1e-6;
    if (target_ < kSnapRows) {
        target_ = 0;
    }
    else if (maxOffset() - target_ < kSnapRows) {
        target_ = maxOffset();
    }
}

void ScrollViewport::scrollNow(double rows) {
    scrollBy(rows);
    displayed_ = target_;
}

void ScrollViewport::oldest() {
    target_ = maxOffset();
}
void ScrollViewport::followTail() {
    target_ = 0;
}

void ScrollViewport::advance(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) {
        throw std::invalid_argument("Invalid scroll animation interval");
    }
    if (snap_ && target_ != std::round(target_) &&
        (quiet_ += seconds) >= kSnapDelaySeconds) {
        target_ = std::clamp(std::round(target_), 0.0, maxOffset());
    }
    // Frame-rate-independent exponential convergence, with a 70 ms time
    // constant.
    displayed_ += (target_ - displayed_) * -std::expm1(-seconds / 0.07);
    if (std::abs(target_ - displayed_) < 0.001) {
        displayed_ = target_;
    }
    clamp();
}

void ScrollViewport::rowsAppended(std::size_t count, std::size_t retainedRows) {
    // Keep both the camera and its destination anchored while reading history.
    // A zero target continues following output, even during return animation.
    if (target_ > 0) {
        target_ += double(count);
        displayed_ += double(count);
    }
    // While returning to the tail, keep easing to zero instead of repeatedly
    // moving the camera away from it as streaming output arrives.
    retained_ = retainedRows;
    clamp();
}

void ScrollViewport::rowsRevealed(std::size_t count,
                                  std::size_t retainedRows,
                                  std::size_t visibleRows) {
    target_ = std::max(0.0, target_ - double(count));
    displayed_ = std::max(0.0, displayed_ - double(count));
    setGeometry(retainedRows, visibleRows);
}

void ScrollViewport::rowsPrepended(std::size_t retainedRows) {
    retained_ = retainedRows;
    clamp();
}

void ScrollViewport::reanchor(std::size_t firstRow, std::size_t retainedRows, std::size_t visibleRows) {
    const bool tail = atTail();
    setGeometry(retainedRows, visibleRows);
    if (tail) {
        return;
    }
    const double position = std::max(0.0, maxOffset() - double(firstRow));
    target_ = displayed_ = std::clamp(position, 0.0, maxOffset());
    quiet_ = 0;
}

bool ScrollViewport::atTail() const noexcept {
    return target_ == 0 && displayed_ == 0;
}

double ScrollViewport::firstPosition() const noexcept {
    return maxOffset() - displayed_;
}

std::size_t ScrollViewport::firstRow() const noexcept {
    return std::size_t(std::floor(firstPosition()));
}

std::size_t ScrollViewport::rowCount() const noexcept {
    if (visible_ == 0) {
        return 0;
    }
    const auto remaining = retained_ - firstRow();
    const auto count = std::min(visible_, remaining);
    return count < remaining && firstPosition() > double(firstRow()) ? count + 1
                                                                     : count;
}

float ScrollViewport::pixelOffset(int cellHeight) const noexcept {
    const float pixels =
        -float(firstPosition() - double(firstRow())) * float(cellHeight);
    // Float conversion must not turn a fractional row into a whole-row offset.
    return std::max(pixels, -std::nextafter(float(cellHeight), 0.0f));
}

ScrollbarState ScrollViewport::scrollbar() const noexcept {
    return {maxOffset() > 0,
            maxOffset() > 0 ? float(firstPosition() / maxOffset()) : 0.0f,
            retained_ > 0
                ? float(std::min(visible_, retained_)) / float(retained_)
                : 1.0f};
}
