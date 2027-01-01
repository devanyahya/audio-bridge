// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

#include "core/outputs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/convert.h"

namespace core {

namespace {

// The same place may be written and read at once when a player sends a frame a second time
// in the last moment. Then the old sample is heard or the new one, both are right.
void set(float& place, float value) noexcept { std::atomic_ref<float>(place).store(value, std::memory_order_relaxed); }
float get(float& place) noexcept { return std::atomic_ref<float>(place).load(std::memory_order_relaxed); }

// What is no number is silence. The limit is far above full scale and keeps the sum of
// several players a number.
float checked(const uint8_t* from) noexcept {
    float value = 0;
    std::memcpy(&value, from, sizeof value);
    return std::isfinite(value) ? std::clamp(value, -1e30f, 1e30f) : 0.0f;
}

}  // namespace

Voice::Voice(uint64_t player, std::vector<uint32_t> channels, size_t room)
    : player_(player),
      channels_(std::move(channels)),
      room_(room),
      // Not set to zero: that would take long for many channels, and nobody reads it without a mark.
      samples_(std::make_unique_for_overwrite<float[]>(channels_.size() * room)),
      marks_(room) {}

Outputs::Outputs(std::vector<Channel> channels, uint32_t frames, double rate)
    : channels_(std::move(channels)),
      frames_(frames),
      ahead_(static_cast<uint64_t>(rate)),
      full_(static_cast<uint32_t>(rate * 0.002) + 1),
      sums_(channels_.size() * frames_),
      used_(channels_.size()),
      gains_(frames_) {
    silence(0);
    silence(1);
}

Voice* Outputs::add(uint64_t player, const std::vector<uint32_t>& channels) {
    clean();
    // Room for the buffer that is being played, and for a second after it.
    const size_t room = frames_ + static_cast<size_t>(ahead_) + 1;
    size_t bytes = channels.size() * room * sizeof(float);
    for (const std::unique_ptr<Voice>& voice : voices_) {
        if (voice) bytes += voice->channels_.size() * voice->room_ * sizeof(float);
    }
    if (bytes > kMostBytes) return nullptr;
    for (size_t i = 0; i < kVoices; ++i) {
        if (voices_[i]) continue;
        voices_[i].reset(new Voice(player, channels, room));
        playing_[i].store(voices_[i].get());
        return voices_[i].get();
    }
    return nullptr;
}

uint64_t Outputs::put(Voice& voice, uint64_t first, const uint8_t* samples, size_t frames) noexcept {
    const uint64_t next = next_.load();
    const uint64_t most = next + ahead_;  // the last number that is not too far ahead
    const uint64_t late = first < next ? std::min<uint64_t>(next - first, frames) : 0;
    if (late == frames || first > most) return late;
    const auto end = static_cast<size_t>(std::min<uint64_t>(frames, most - first + 1));

    const size_t channels = voice.channels_.size();
    const size_t frameBytes = channels * sizeof(float);
    for (auto at = static_cast<size_t>(late); at < end;) {
        // Up to where the ring begins again.
        const auto place = static_cast<size_t>((first + at) % voice.room_);
        const size_t count = std::min(end - at, voice.room_ - place);
        for (size_t c = 0; c < channels; ++c) {
            const uint8_t* from = samples + at * frameBytes + c * sizeof(float);
            float* to = voice.samples_.get() + c * voice.room_ + place;
            for (size_t i = 0; i < count; ++i) set(to[i], checked(from + i * frameBytes));
        }
        for (size_t i = 0; i < count; ++i) {
            voice.marks_[place + i].store(first + at + i + 1, std::memory_order_release);
        }
        at += count;
    }
    return late;
}

void Outputs::letGo(Voice* voice) noexcept {
    if (voice) voice->leaves_.store(true);
}

void Outputs::clean() noexcept {
    for (size_t i = 0; i < kVoices; ++i) {
        if (voices_[i] && !playing_[i].load()) voices_[i].reset();
    }
}

size_t Outputs::count(uint64_t player) const noexcept {
    return static_cast<size_t>(
        std::count_if(voices_.begin(), voices_.end(), [player](const std::unique_ptr<Voice>& voice) {
            return voice && voice->player_ == player;
        }));
}

// From here on: threads of the driver. No memory is taken and no lock.

void Outputs::silence(size_t half) noexcept {
    for (const Channel& channel : channels_) {
        std::memset(channel.halves[half], 0, sampleBytes(channel.type) * frames_);
    }
}

void Outputs::fill(size_t half, uint64_t first) noexcept {
    // Before anything is looked at: who sends from now on is too late for this buffer.
    next_.store(first + frames_);
    std::fill(used_.begin(), used_.end(), uint8_t{0});
    for (std::atomic<Voice*>& place : playing_) {
        Voice* voice = place.load();
        // After this the voice is no longer ours.
        if (voice && !mix(*voice, first)) place.store(nullptr);
    }
    bool any = false;
    for (size_t c = 0; c < channels_.size(); ++c) {
        const Channel& channel = channels_[c];
        if (used_[c]) {
            fromFloat(channel.type, sums_.data() + c * frames_, channel.halves[half], frames_);
            any = true;
        } else {
            std::memset(channel.halves[half], 0, sampleBytes(channel.type) * frames_);
        }
    }
    quiet_.store(any ? 0 : std::min(quiet_.load() + 1, 1000u));
}

// Adds one buffer of a voice. False when it leaves and nothing is left of it.
bool Outputs::mix(Voice& voice, uint64_t first) noexcept {
    const bool leaves = voice.leaves_.load();
    const auto start = static_cast<size_t>(first % voice.room_);
    const auto placeOf = [&](size_t i) { return start + i < voice.room_ ? start + i : start + i - voice.room_; };

    bool any = false;
    bool plain = true;  // all there and at full level, as mostly
    size_t begin = frames_;  // of the sound that goes on; frames_: there is none
    for (size_t i = 0; i < frames_; ++i) {
        const bool sent = voice.marks_[placeOf(i)].load(std::memory_order_acquire) == first + i + 1;
        if (!sent) {
            voice.level_ = 0;
        } else if (leaves) {
            voice.level_ -= voice.level_ > 0 ? 1 : 0;
        } else {
            voice.level_ += voice.level_ < full_ ? 1 : 0;
        }
        if (voice.level_ > 0) {
            if (begin == frames_) begin = i;
            gains_[i] = voice.level_ == full_ ? 1.0f : static_cast<float>(voice.level_) / static_cast<float>(full_);
            any = true;
        } else {
            gains_[i] = 0;
            if (begin != frames_ && !sent) bringDown(begin, i);
            begin = frames_;
        }
        plain = plain && voice.level_ == full_;
    }
    if (any) {
        for (size_t c = 0; c < voice.channels_.size(); ++c) {
            const size_t output = voice.channels_[c];
            // Opened again with fewer outputs: the choice stays, what is for the missing ones is lost.
            if (output >= channels_.size()) continue;
            float* sum = sums_.data() + output * frames_;
            if (!used_[output]) std::fill_n(sum, frames_, 0.0f);
            used_[output] = 1;
            float* from = voice.samples_.get() + c * voice.room_;
            if (plain) {
                for (size_t i = 0; i < frames_; ++i) sum[i] += get(from[placeOf(i)]);
            } else {
                for (size_t i = 0; i < frames_; ++i) {
                    if (gains_[i] > 0) sum[i] += get(from[placeOf(i)]) * gains_[i];
                }
            }
        }
    }
    return !leaves || voice.level_ > 0;
}

// The sound of this voice ends in the middle of the buffer, before frame `end`.
void Outputs::bringDown(size_t begin, size_t end) noexcept {
    const size_t count = std::min<size_t>(end - begin, full_ - 1);
    for (size_t i = 1; i <= count; ++i) gains_[end - i] *= static_cast<float>(i) / static_cast<float>(count + 1);
}

}  // namespace core
