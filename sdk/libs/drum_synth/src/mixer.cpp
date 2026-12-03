#include "drum_mixer.hpp"

#include <algorithm>
#include <cmath>
#include <mutex> // std::lock_guard

namespace drum {

namespace {

constexpr float kHalfPi = 1.57079633f;

} // namespace

Mixer::Mixer(uint32_t sample_rate)
    : sample_rate_(sample_rate)
    , fade_frames_(std::max<uint32_t>(1, static_cast<uint32_t>(kFadeSeconds * sample_rate))) {
    frames_per_step_ = sample_rate_ * 60.0 / (120.0 * 4.0);
}

Mixer::~Mixer() = default;

// ---- Control side ----

bool Mixer::push(const Command &command) {
    // Called with push_mutex_ held
    const size_t head = head_.load(std::memory_order_relaxed);
    const size_t tail = tail_.load(std::memory_order_acquire);
    if (head - tail >= kQueueSize) {
        return false;
    }
    queue_[head & (kQueueSize - 1)] = command;
    head_.store(head + 1, std::memory_order_release);
    return true;
}

bool Mixer::set_sample(size_t pad, std::vector<int16_t> &pcm) {
    if (pad >= kMaxPads) {
        return false;
    }
    std::lock_guard<SpinLock> lock(push_mutex_);
    if (head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_acquire) >=
        kQueueSize) {
        return false;
    }
    for (size_t i = 0; i < kMaxSamples; i++) {
        auto &slot = slots_[i];
        if (slot.state.load(std::memory_order_acquire) != SlotState::Free) {
            continue;
        }
        slot.pcm = std::move(pcm);
        pcm.clear();
        // The queue's release publishes the samples to the audio thread
        slot.state.store(SlotState::Live, std::memory_order_relaxed);
        Command c{Op::Assign};
        c.pad = static_cast<uint8_t>(pad);
        c.slot = static_cast<int16_t>(i);
        push(c);
        return true;
    }
    return false;
}

bool Mixer::set_pad_mix(size_t pad, float gain, float pan, uint8_t choke_group) {
    if (pad >= kMaxPads || !std::isfinite(gain) || !std::isfinite(pan)) {
        return false;
    }
    const float angle = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * 0.5f * kHalfPi;
    gain = std::max(gain, 0.0f);
    Command c{Op::PadMix};
    c.pad = static_cast<uint8_t>(pad);
    c.value = choke_group;
    c.x = gain * std::cos(angle);
    c.y = gain * std::sin(angle);
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(c);
}

bool Mixer::trigger(size_t pad, Level level) {
    if (pad >= kMaxPads) {
        return false;
    }
    Command c{Op::Trigger};
    c.pad = static_cast<uint8_t>(pad);
    c.value = level;
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(c);
}

bool Mixer::set_step(size_t pad, size_t step, Level level) {
    if (pad >= kMaxPads || step >= kSteps || level > Accent) {
        return false;
    }
    Command c{Op::Step};
    c.pad = static_cast<uint8_t>(pad);
    c.step = static_cast<uint8_t>(step);
    c.value = level;
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(c);
}

bool Mixer::set_tempo(float bpm) {
    if (!std::isfinite(bpm)) {
        return false;
    }
    Command c{Op::Tempo};
    c.x = std::clamp(bpm, 30.0f, 300.0f);
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(c);
}

bool Mixer::set_playing(bool playing) {
    Command c{Op::Play};
    c.value = playing ? 1 : 0;
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(c);
}

bool Mixer::silence() {
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(Command{Op::Silence});
}

bool Mixer::set_master_gain(float gain) {
    if (!std::isfinite(gain)) {
        return false;
    }
    Command c{Op::Master};
    c.x = std::clamp(gain, 0.0f, 4.0f);
    std::lock_guard<SpinLock> lock(push_mutex_);
    return push(c);
}

size_t Mixer::collect() {
    std::lock_guard<SpinLock> lock(push_mutex_);
    size_t freed = 0;
    for (auto &slot : slots_) {
        if (slot.state.load(std::memory_order_acquire) == SlotState::Retired) {
            std::vector<int16_t>().swap(slot.pcm);
            slot.state.store(SlotState::Free, std::memory_order_release);
            freed++;
        }
    }
    return freed;
}

// ---- Audio side ----

void Mixer::release(int16_t slot) {
    if (slot < 0) {
        return;
    }
    auto &s = slots_[static_cast<size_t>(slot)];
    if (--s.refs == 0) {
        s.state.store(SlotState::Retired, std::memory_order_release);
    }
}

void Mixer::stop_voice(Voice &voice) {
    release(voice.slot);
    voice.slot = -1;
    voice.fade_left = 0;
}

void Mixer::fade(Voice &voice) {
    if (voice.delay > 0) {
        stop_voice(voice); // hasn't started yet: nothing to fade
    } else if (voice.fade_left == 0) {
        voice.fade_left = fade_frames_;
    }
}

void Mixer::apply(const Command &c) {
    switch (c.op) {
    case Op::Assign: {
        auto &pad = pads_[c.pad];
        slots_[static_cast<size_t>(c.slot)].refs = 1; // the pad's reference
        const int16_t old = pad.slot;
        pad.slot = c.slot;
        release(old);
        break;
    }
    case Op::PadMix:
        pads_[c.pad].gain_l = c.x;
        pads_[c.pad].gain_r = c.y;
        pads_[c.pad].group = c.value;
        break;
    case Op::Trigger:
        start(c.pad, static_cast<Level>(c.value), 0);
        break;
    case Op::Step:
        pattern_[c.pad][c.step] = c.value;
        break;
    case Op::Tempo:
        frames_per_step_ = sample_rate_ * 60.0 / (double(c.x) * 4.0);
        anchor_frame_ = next_step_frame_;
        steps_since_anchor_ = 0;
        break;
    case Op::Play:
        playing_ = c.value != 0;
        if (playing_) {
            step_ = 0;
            anchor_frame_ = next_step_frame_ = double(clock_);
            steps_since_anchor_ = 0;
        } else {
            current_step_.store(-1, std::memory_order_relaxed);
        }
        break;
    case Op::Silence:
        for (auto &v : voices_) {
            if (v.slot >= 0) {
                fade(v);
            }
        }
        break;
    case Op::Master:
        master_ = c.x;
        break;
    }
}

void Mixer::start(size_t pad_index, Level level, size_t offset) {
    const auto &pad = pads_[pad_index];
    if (level == Off || pad.slot < 0 || slots_[static_cast<size_t>(pad.slot)].pcm.empty()) {
        return;
    }

    // Choke: the hit cuts every voice in its group
    if (pad.group != 0) {
        for (auto &v : voices_) {
            if (v.slot >= 0 && v.group == pad.group) {
                fade(v);
            }
        }
    }

    // Steal: past kMaxVoices sounding, fade out the oldest
    Voice *oldest = nullptr;
    size_t sounding = 0;
    for (auto &v : voices_) {
        if (v.slot >= 0 && v.fade_left == 0) {
            sounding++;
            if (!oldest || v.serial - next_serial_ < oldest->serial - next_serial_) {
                oldest = &v;
            }
        }
    }
    if (sounding >= kMaxVoices && oldest) {
        fade(*oldest);
        steals_.fetch_add(1, std::memory_order_relaxed);
    }

    // A free voice, or else cut the oldest one that is fading (there always
    // is one: only kMaxVoices of the kVoiceSlots can be sounding)
    Voice *voice = nullptr;
    for (auto &v : voices_) {
        if (v.slot < 0) {
            voice = &v;
            break;
        }
        if (v.fade_left != 0 &&
            (!voice || v.serial - next_serial_ < voice->serial - next_serial_)) {
            voice = &v;
        }
    }
    if (!voice) {
        return;
    }
    if (voice->slot >= 0) {
        stop_voice(*voice);
    }

    const float level_gain = level == Accent ? 1.0f : 0.5f;
    voice->slot = pad.slot;
    slots_[static_cast<size_t>(pad.slot)].refs++;
    voice->pad = static_cast<uint8_t>(pad_index);
    voice->group = pad.group;
    voice->pos = 0;
    voice->delay = offset;
    voice->gain_l = pad.gain_l * level_gain;
    voice->gain_r = pad.gain_r * level_gain;
    voice->fade_left = 0;
    voice->serial = next_serial_++;
}

void Mixer::mix_chunk(float *acc, size_t frames) {
    const float fade_step = 1.0f / static_cast<float>(fade_frames_);
    for (auto &v : voices_) {
        if (v.slot < 0) {
            continue;
        }
        if (v.delay >= frames) {
            v.delay -= frames;
            continue;
        }
        const auto &pcm = slots_[static_cast<size_t>(v.slot)].pcm;
        const int16_t *samples = pcm.data();
        const size_t length = pcm.size();
        size_t i = v.delay;
        v.delay = 0;
        for (; i < frames; i++) {
            if (v.pos >= length) {
                stop_voice(v);
                break;
            }
            float s = static_cast<float>(samples[v.pos++]) * (1.0f / 32768.0f);
            if (v.fade_left) {
                s *= static_cast<float>(v.fade_left) * fade_step;
                if (--v.fade_left == 0) {
                    stop_voice(v);
                    break;
                }
            }
            acc[i * 2] += s * v.gain_l;
            acc[i * 2 + 1] += s * v.gain_r;
        }
    }
}

void Mixer::mix(int16_t *stereo, size_t frames) {
    // Commands first, so a trigger lands at the start of this block
    size_t tail = tail_.load(std::memory_order_relaxed);
    const size_t head = head_.load(std::memory_order_acquire);
    for (; tail != head; tail++) {
        apply(queue_[tail & (kQueueSize - 1)]);
    }
    tail_.store(tail, std::memory_order_release);

    uint32_t clipped = 0;
    size_t done = 0;
    while (done < frames) {
        const size_t n = std::min(kChunkFrames, frames - done);

        // Steps that fall in this chunk start at their exact frame
        while (playing_ && next_step_frame_ < double(clock_ + n)) {
            const double at = next_step_frame_ - double(clock_);
            const size_t offset = at > 0.0 ? static_cast<size_t>(at) : 0;
            for (size_t pad = 0; pad < kMaxPads; pad++) {
                if (pattern_[pad][step_] != Off) {
                    start(pad, static_cast<Level>(pattern_[pad][step_]), offset);
                }
            }
            current_step_.store(static_cast<int>(step_), std::memory_order_relaxed);
            step_ = (step_ + 1) % kSteps;
            next_step_frame_ = anchor_frame_ + double(++steps_since_anchor_) * frames_per_step_;
        }

        std::fill_n(acc_.begin(), n * 2, 0.0f);
        mix_chunk(acc_.data(), n);
        int16_t *out = stereo + done * 2;
        for (size_t i = 0; i < n * 2; i++) {
            const long sum = out[i] + std::lrint(acc_[i] * master_ * 32767.0f);
            if (sum > 32767 || sum < -32768) {
                clipped++;
            }
            out[i] = static_cast<int16_t>(std::clamp<long>(sum, -32768, 32767));
        }
        done += n;
        clock_ += n;
    }

    size_t active = 0;
    for (const auto &v : voices_) {
        active += v.slot >= 0;
    }
    active_voices_.store(active, std::memory_order_relaxed);
    if (clipped) {
        clipped_.fetch_add(clipped, std::memory_order_relaxed);
    }
    frames_.store(static_cast<uint32_t>(clock_), std::memory_order_relaxed);
}

} // namespace drum
