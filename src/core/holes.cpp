// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/holes.h"

#include <algorithm>
#include <cmath>

#include "core/clock.h"

namespace core {

namespace {
constexpr int kProof = 16;     // steady blocks that make a driver exact
constexpr int kTrust = 8;      // steady blocks an exact driver needs before the next jump counts at once
constexpr int kPatience = 8;   // blocks an inexact driver must stay ahead
}  // namespace

void HoleFinder::start(uint32_t frames, double rate) noexcept {
    *this = HoleFinder();
    frames_ = frames;
    rate_ = rate;
    longest_ = static_cast<int64_t>(rate * 10);
}

uint64_t HoleFinder::next(const Block& block) noexcept {
    uint64_t hole = 0;
    const int64_t advance = frames_ * (1 + static_cast<int64_t>(block.skipped));
    if (!any_) {
        any_ = true;
        firstTime_ = block.time;
        // counted_ is the first frame of the current block, which is 0 now.
    } else {
        if (block.hasPosition && hasLast_ && !useless_) {
            // The difference is right even when the counter went over its end.
            const int64_t ahead = static_cast<int64_t>(block.position - last_) - advance;
            hole = byPosition(ahead, block);
        } else if (!block.hasPosition && block.warned) {
            hole = byClock(block);
        }
        counted_ += advance + static_cast<int64_t>(hole);
    }
    hasLast_ = block.hasPosition;
    last_ = block.position;
    lastTime_ = block.time;
    return hole;
}

uint64_t HoleFinder::byPosition(int64_t ahead, const Block& block) noexcept {
    if (exact_) {
        if (ahead == 0) {
            steady_ = std::min(steady_ + 1, kProof);
            return 0;
        }
        const bool trusted = steady_ >= kTrust;
        steady_ = 0;
        if (trusted) {
            // A step back, or a jump too long to be true, is a counter that was set anew.
            return ahead > 0 && ahead <= longest_ ? static_cast<uint64_t>(ahead) : 0;
        }
        exact_ = false;
        offset_ = 0;
        ahead_ = 0;
    } else {
        steady_ = ahead == 0 ? steady_ + 1 : 0;
    }

    if (ahead > longest_ || ahead < -longest_) {  // set anew
        offset_ = 0;
        ahead_ = 0;
        return 0;
    }
    offset_ = std::max<int64_t>(offset_ + ahead, 0);

    uint64_t hole = 0;
    if (offset_ >= frames_) {
        least_ = ahead_ == 0 ? offset_ : std::min(least_, offset_);
        if (++ahead_ >= kPatience) {
            ahead_ = 0;
            const double passed = static_cast<double>(block.time - firstTime_) / kSecond * rate_;
            const double slack = passed * 0.005 + rate_ * 0.1 + 4.0 * static_cast<double>(frames_);
            const auto claimed = static_cast<double>(counted_ + frames_ + least_);
            if (claimed > passed + slack) {
                useless_ = true;  // less time has passed than this position says
                return 0;
            }
            hole = static_cast<uint64_t>(least_);
            offset_ -= least_;
        }
    } else {
        ahead_ = 0;
    }
    if (steady_ >= kProof && ahead_ == 0) {
        exact_ = true;
        steady_ = kProof;
        offset_ = 0;
    }
    return hole;
}

uint64_t HoleFinder::byClock(const Block& block) const noexcept {
    const double passed = static_cast<double>(block.time - lastTime_) / kSecond * rate_;
    const double missing = passed - static_cast<double>(frames_) * (1.0 + static_cast<double>(block.skipped));
    const double blocks = std::floor(missing / static_cast<double>(frames_) + 0.25);
    if (blocks < 1) return 0;
    const auto hole = static_cast<int64_t>(blocks) * frames_;
    return hole <= longest_ ? static_cast<uint64_t>(hole) : 0;
}

}  // namespace core
