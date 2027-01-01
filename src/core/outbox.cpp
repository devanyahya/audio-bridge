// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/outbox.h"

#include <utility>

#include "core/message.h"

namespace core {

namespace {
constexpr size_t kWriteBytes = 64 * 1024;
}

void Outbox::clear() { *this = Outbox(); }

void Outbox::text(std::string_view json) {
    std::vector<uint8_t> bytes = textMessage(json);
    textBytes_ += bytes.size();
    items_.push_back({Kind::Text, std::move(bytes), 0, ++texts_});
}

void Outbox::lostByCard(uint64_t frames) {
    items_.push_back({Kind::LostByCard, {}, frames});
    joinLosses(items_.size() - 1);
}

void Outbox::sound(std::vector<uint8_t> message, uint32_t frames, uint64_t most) {
    items_.push_back({Kind::Sound, std::move(message), frames});
    ++sounds_;
    waiting_ += frames;
    while (sounds_ > 1 && waiting_ + flying_ > most) dropOldestSound();
}

void Outbox::position(std::vector<uint8_t> message) {
    position_ = std::move(message);
    positionAfter_ = texts_;
}

void Outbox::dropOldestSound() {
    for (size_t i = 0; i < items_.size(); ++i) {
        Item& item = items_[i];
        if (item.kind != Kind::Sound) continue;
        --sounds_;
        waiting_ -= item.frames;
        dropped_ += item.frames;
        item.kind = Kind::LostByReader;
        item.bytes = {};
        joinLosses(i);
        return;
    }
}

// Losses with neither text nor sound between them become one of each kind, so that a
// reader that has stopped for good costs no more and more memory.
void Outbox::joinLosses(size_t at) {
    const auto isLoss = [this](size_t i) {
        return items_[i].kind == Kind::LostByCard || items_[i].kind == Kind::LostByReader;
    };
    size_t from = at;
    while (from > 0 && isLoss(from - 1)) --from;
    size_t to = at + 1;
    while (to < items_.size() && isLoss(to)) ++to;
    if (to - from < 2) return;

    uint64_t card = 0;
    uint64_t reader = 0;
    for (size_t i = from; i < to; ++i) {
        (items_[i].kind == Kind::LostByCard ? card : reader) += items_[i].frames;
    }
    size_t used = from;
    if (card > 0) items_[used++] = {Kind::LostByCard, {}, card};
    if (reader > 0) items_[used++] = {Kind::LostByReader, {}, reader};
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(used),
                 items_.begin() + static_cast<std::ptrdiff_t>(to));
}

bool Outbox::take(std::vector<uint8_t>& bytes, bool withPosition) {
    bytes.clear();
    flying_ = 0;
    tookPosition_ = false;
    while (bytes.size() < kWriteBytes) {
        if (withPosition && !position_.empty() && textsTaken_ >= positionAfter_) {
            bytes.insert(bytes.end(), position_.begin(), position_.end());
            position_.clear();
            tookPosition_ = true;
            continue;
        }
        if (items_.empty()) break;
        Item& item = items_.front();
        if (item.kind == Kind::LostByCard || item.kind == Kind::LostByReader) {
            item.bytes = textMessage(sayLost(item.kind == Kind::LostByCard ? "card" : "reader", item.frames));
            item.kind = Kind::Text;
            textBytes_ += item.bytes.size();
        }
        if (!bytes.empty() && bytes.size() + item.bytes.size() > kWriteBytes) break;
        if (item.kind == Kind::Sound) {
            --sounds_;
            waiting_ -= item.frames;
            flying_ += item.frames;
        } else {
            textBytes_ -= item.bytes.size();
            if (item.number > 0) textsTaken_ = item.number;
        }
        if (bytes.empty()) {
            bytes = std::move(item.bytes);
        } else {
            bytes.insert(bytes.end(), item.bytes.begin(), item.bytes.end());
        }
        items_.pop_front();
    }
    return !bytes.empty();
}

}  // namespace core
