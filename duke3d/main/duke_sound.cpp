// Duke's sound on Viper: the Apogee mixer (audiolib/, through its driver
// audiolib/dsl.c) runs on the engine's thread, each time the engine hands the
// turn to loop(), and fills a ring some 120 ms ahead; the audio tap reads the
// ring at the device's rate. Only the ring's two positions cross between the
// threads; the mixer, its voices and the sounds are the engine thread's.
// (Wolfenstein 3D's sound works the same way: ../../wolf3d/main/
// wolf3d_sound.cpp.)

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include "duke_platform.h"
#include "viper_app.h"

namespace {

// Mono samples at the mixer's rate (11 kHz): 4096 is 370 ms
constexpr uint32_t kRingFrames = 4096;
// How far ahead the engine mixes: ~120 ms at 11 kHz
constexpr uint32_t kAheadFrames = 1344;

struct Sound {
    int16_t ring[kRingFrames] = {};
    std::atomic<uint32_t> write{0}; // samples written, ever (wraps)
    std::atomic<uint32_t> read{0};  // samples read
    std::atomic<uint32_t> step{0};  // ring samples per output frame, 16.16
    std::atomic<uint32_t> calls{0}; // the tap's calls, ever
    uint32_t calls_seen = 0;        // as fill() last saw them
    uint32_t phase = 0;             // 16.16, between ring samples
    uint32_t rate = 0;              // the mixer's, once it plays
    bool tap = false;
    uint64_t mixed_us = 0; // the time the mixer has mixed up to (fill())
};

Sound *s = nullptr;

// The audio task: the ring, at the device's rate, added to the block (the
// same sample to the left and the right)
void tap(int16_t *samples, uint32_t frames, void *) {
    s->calls.fetch_add(1, std::memory_order_relaxed);
    const uint32_t step = s->step.load(std::memory_order_relaxed);
    if (step == 0) {
        return; // the mixer isn't playing yet
    }
    uint32_t read = s->read.load(std::memory_order_relaxed);
    const uint32_t write = s->write.load(std::memory_order_acquire);
    for (uint32_t i = 0; i < frames; i++) {
        if (write - read < 2) {
            break; // ran dry: the engine is busy (loading a level)
        }
        const int32_t a = s->ring[read % kRingFrames];
        const int32_t b = s->ring[(read + 1) % kRingFrames];
        const int32_t v = a + (((b - a) * static_cast<int32_t>(s->phase >> 4)) >> 12);
        for (int c = 0; c < 2; c++) {
            const int32_t out = v + samples[i * 2 + c];
            samples[i * 2 + c] = static_cast<int16_t>(out > 32767    ? 32767
                                                      : out < -32768 ? -32768
                                                                     : out);
        }
        s->phase += step;
        read += s->phase >> 16;
        s->phase &= 0xffff;
    }
    s->read.store(read, std::memory_order_release);
}

} // namespace

extern "C" {

void duke_sound_start(void) {
    s = new Sound;
    s->tap = viper_audio_sample_rate() != 0 && viper_audio_tap_install(tap, nullptr);
}

void duke_sound_stop(void) {
    if (!s) {
        return;
    }
    if (s->tap) {
        viper_audio_tap_remove();
    }
    delete s;
    s = nullptr;
}

// The engine's thread: while the tap runs, mixes up to kAheadFrames ahead of
// it. While it doesn't (no tap, or one that isn't being called: the
// simulator's tests, between the frames they listen to), mixes the time that
// has passed, dropping the oldest unread samples when the ring has no room,
// so the game's sounds still end when they would have. The game waits on
// that in places: a sound's lock that the mixer clears when it ends.
void duke_sound_fill(void) {
    if (!s) {
        return;
    }
    const uint32_t rate = duke_sound_rate();
    if (rate == 0) {
        return; // the game hasn't started its sound (or has none)
    }
    const uint64_t now = viper_time_us();
    if (rate != s->rate) {
        s->rate = rate;
        s->mixed_us = now;
        const uint32_t out = viper_audio_sample_rate();
        // (in 32 bits: the mixer's rate is under 65536)
        s->step.store(out && rate < 65536 ? (rate << 16) / out : 0, std::memory_order_relaxed);
    }
    // What time asks for, at most a ring's worth (after a long load)
    const uint64_t behind_us = now > s->mixed_us ? now - s->mixed_us : 0;
    const uint32_t by_time =
        static_cast<uint32_t>(std::min<uint64_t>(behind_us * rate / 1000000, kRingFrames - 1));
    const uint32_t write = s->write.load(std::memory_order_relaxed);
    uint32_t want = by_time;
    const uint32_t calls = s->calls.load(std::memory_order_relaxed);
    const bool tapping = calls != s->calls_seen;
    s->calls_seen = calls;
    if (tapping) {
        // The tap keeps time: the ring stays kAheadFrames ahead of it
        const uint32_t level = write - s->read.load(std::memory_order_acquire);
        want = kAheadFrames - std::min(kAheadFrames, level);
        s->mixed_us = now;
    } else if (s->tap) {
        // Room for it: move the tap's position past what it hasn't read
        uint32_t read = s->read.load(std::memory_order_acquire);
        while (write + want - read > kRingFrames - 1 &&
               !s->read.compare_exchange_weak(read, write + want - (kRingFrames - 1),
                                              std::memory_order_acq_rel)) {
        }
    } else {
        s->read.store(write + want, std::memory_order_relaxed); // nothing reads
    }
    // Time mixed: what was asked, and no more than now
    if (!tapping) {
        s->mixed_us = std::min<uint64_t>(now, s->mixed_us + uint64_t(want) * 1000000 / rate);
        if (behind_us * rate / 1000000 >= kRingFrames - 1) {
            s->mixed_us = now; // (fell a ring behind: start again from now)
        }
    }
    uint32_t pos = write;
    while (want > 0) {
        const uint32_t at = pos % kRingFrames;
        const uint32_t n = std::min(want, kRingFrames - at);
        duke_sound_render(&s->ring[at], static_cast<int>(n));
        pos += n;
        want -= n;
    }
    s->write.store(pos, std::memory_order_release);
}

} // extern "C"
