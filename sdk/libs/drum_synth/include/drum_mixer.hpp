#pragma once

// A playback mixer and step sequencer for rendered drum voices (the Drum
// Machine's, and the Cowbell app's). It runs inside an audio tap: mix() adds a
// block of stereo audio to the engine's buffer, firing sequencer steps at
// exact frames inside the block. Everything else is called
// from the app's own threads and reaches the audio thread through a command
// queue, so mix() never waits on a lock, allocates, or frees.
//
// Sample lifetime: set_sample() parks the new PCM in a slot and queues it. The
// audio thread maps the pad to it and counts references (the pad, plus every
// voice playing it). When the last one goes, the slot is marked retired, and
// collect() frees it on the caller's thread. Voices already playing an old
// sample finish on it.
//
// Plain C++ (no FreeRTOS), so the host simulator's tests run it as is.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace drum {

class Mixer {
  public:
    static constexpr size_t kMaxPads = 16;
    static constexpr size_t kSteps = 16;
    static constexpr size_t kMaxVoices = 16;  ///< sounding at once
    static constexpr size_t kVoiceSlots = 24; ///< plus voices fading out after a steal or choke
    static constexpr size_t kMaxSamples = 40; ///< sample slots: pads, plus old ones still playing
    static constexpr float kFadeSeconds = 0.002f; ///< choke and steal fade

    /// A step's level: off, a normal hit (6 dB down), or an accented one.
    enum Level : uint8_t { Off = 0, Normal = 1, Accent = 2 };

    explicit Mixer(uint32_t sample_rate);
    ~Mixer();
    Mixer(const Mixer &) = delete;
    Mixer &operator=(const Mixer &) = delete;

    uint32_t sample_rate() const { return sample_rate_; }

    // ---- Control side: any thread but the audio thread ----

    /// Gives pad `pad` a new sample: mono PCM at the mixer's rate, rendered at
    /// full (accented) level. New hits use it from the next block on.
    /// False if no sample slot is free (call collect()) or the queue is full;
    /// `pcm` is then left as it was.
    bool set_sample(size_t pad, std::vector<int16_t> &pcm);
    /// Gain (linear), pan (-1 left .. 1 right, equal power) and choke group
    /// (0 for none). A hit chokes every voice in its group, its own pad's too.
    bool set_pad_mix(size_t pad, float gain, float pan, uint8_t choke_group);
    /// Plays a pad now (at the start of the next block).
    bool trigger(size_t pad, Level level = Accent);
    bool set_step(size_t pad, size_t step, Level level);
    bool set_tempo(float bpm);
    /// Starts the pattern from step 0, or stops it (sounding voices ring out).
    bool set_playing(bool playing);
    /// Fades out every voice.
    bool silence();
    /// Linear gain on the whole mix (default 0.5, headroom for 16 voices).
    bool set_master_gain(float gain);
    /// Frees samples no pad or voice uses any more. Returns how many.
    size_t collect();

    /// The step that last played, or -1 while stopped.
    int current_step() const { return current_step_.load(std::memory_order_relaxed); }
    size_t active_voices() const { return active_voices_.load(std::memory_order_relaxed); }
    uint32_t steals() const { return steals_.load(std::memory_order_relaxed); }
    /// Output samples that hit full scale.
    uint32_t clipped() const { return clipped_.load(std::memory_order_relaxed); }
    /// Audio frames mixed since construction (wraps after about 37 hours at
    /// 32 kHz; 32 bits so it stays lock-free on the ESP32-S3).
    uint32_t frames() const { return frames_.load(std::memory_order_relaxed); }

    // ---- Audio side: only the audio thread ----

    /// Adds `frames` frames of the mix to `stereo` (interleaved int16),
    /// saturating at full scale.
    void mix(int16_t *stereo, size_t frames);

  private:
    enum class Op : uint8_t { Assign, PadMix, Trigger, Step, Tempo, Play, Silence, Master };
    struct Command {
        Op op;
        uint8_t pad = 0;
        uint8_t step = 0;
        uint8_t value = 0;
        int16_t slot = -1;
        float x = 0.0f;
        float y = 0.0f;
    };
    static constexpr size_t kQueueSize = 256;   // a power of two
    static constexpr size_t kChunkFrames = 128; // mixed at a time, into acc_

    enum class SlotState : uint32_t { Free, Live, Retired }; // 32 bits: lock-free on the ESP32-S3
    struct SampleSlot {
        std::vector<int16_t> pcm; // immutable while Live
        std::atomic<SlotState> state{SlotState::Free};
        int refs = 0; // audio thread only
    };

    struct Voice {
        int16_t slot = -1; ///< -1: unused
        uint8_t pad = 0;
        uint8_t group = 0;
        size_t pos = 0;
        size_t delay = 0; ///< frames into the next block before it starts
        float gain_l = 0.0f, gain_r = 0.0f;
        uint32_t fade_left = 0; ///< frames of fade-out left (0: not fading)
        uint32_t serial = 0;    ///< start order, for stealing the oldest
    };

    struct Pad {
        int16_t slot = -1;
        float gain_l = 0.70710678f, gain_r = 0.70710678f;
        uint8_t group = 0;
    };

    bool push(const Command &command);
    void apply(const Command &command);
    void start(size_t pad, Level level, size_t offset);
    void release(int16_t slot);
    void fade(Voice &voice);
    void stop_voice(Voice &voice);
    void mix_chunk(float *acc, size_t frames);

    const uint32_t sample_rate_;
    const uint32_t fade_frames_;

    // A lock for the producers: a spin on an atomic flag. ELF apps have no
    // std::mutex (the firmware doesn't export pthreads), and only the app's own
    // threads take it, for a few stores; the audio thread never does.
    class SpinLock {
      public:
        void lock() {
            while (locked_.exchange(true, std::memory_order_acquire)) {
            }
        }
        void unlock() { locked_.store(false, std::memory_order_release); }

      private:
        std::atomic<bool> locked_{false};
    };

    // Command queue: many producers (under push_mutex_), one consumer
    SpinLock push_mutex_;
    std::array<Command, kQueueSize> queue_{};
    std::atomic<size_t> head_{0}; // next to write
    std::atomic<size_t> tail_{0}; // next to read

    std::array<SampleSlot, kMaxSamples> slots_;

    // Audio thread state
    std::array<Pad, kMaxPads> pads_{};
    std::array<Voice, kVoiceSlots> voices_{};
    std::array<std::array<uint8_t, kSteps>, kMaxPads> pattern_{};
    uint32_t next_serial_ = 0;
    float master_ = 0.5f;
    bool playing_ = false;
    double frames_per_step_ = 0.0;
    // Step n since the anchor plays at anchor_frame_ + n * frames_per_step_
    // (on clock_), computed fresh each time so rounding never accumulates.
    // A tempo change re-anchors at the next step.
    double anchor_frame_ = 0.0;
    uint64_t steps_since_anchor_ = 0;
    double next_step_frame_ = 0.0;
    size_t step_ = 0;
    uint64_t clock_ = 0; // frames mixed
    // Float mix of one chunk. A member, not on the audio task's small stack.
    std::array<float, kChunkFrames * 2> acc_{};

    // Status for the control side
    std::atomic<int> current_step_{-1};
    std::atomic<size_t> active_voices_{0};
    std::atomic<uint32_t> steals_{0};
    std::atomic<uint32_t> clipped_{0};
    std::atomic<uint32_t> frames_{0};
};

} // namespace drum
