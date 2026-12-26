#include "gb_link_cable.hpp"

#include <algorithm>
#include <utility>

namespace gbc {

namespace {
/// SC bit 7 (transfer enabled) and bit 0 (internal clock)
constexpr uint8_t kStart = 0x80;
constexpr uint8_t kInternal = 0x01;

bool armed(uint8_t sc) { return (sc & (kStart | kInternal)) == kStart; }

void hash(uint32_t &h, uint8_t b) { h = (h ^ b) * 16777619u; }
} // namespace

LinkCable::LinkCable(SerialPort &port, Send send, Clock now_us, Pump pump, Yield yield)
    : port_(port)
    , send_(std::move(send))
    , now_us_(now_us)
    , pump_(std::move(pump))
    , yield_(std::move(yield)) {}

const char *LinkCable::to_string(Event e) {
    switch (e) {
    case Event::Armed:
        return "armed";
    case Event::SbChanged:
        return "sb-changed";
    case Event::Disarmed:
        return "disarmed";
    case Event::ClockStarted:
        return "clock-started";
    case Event::ReadyIn:
        return "ready-in";
    case Event::ReadyStale:
        return "ready-stale";
    case Event::UnreadyIn:
        return "unready-in";
    case Event::ClockIn:
        return "clock-in";
    case Event::ClockApplied:
        return "clock-applied";
    case Event::ClockDropped:
        return "clock-dropped";
    case Event::Clocked:
        return "clocked";
    case Event::NoAnswer:
        return "no-answer";
    case Event::Held:
        return "held";
    case Event::Paced:
        return "paced";
    case Event::Waited:
        return "waited";
    }
    return "?";
}

void LinkCable::record(Event e, uint8_t a, uint8_t b) {
    trace_[trace_next_] = {.t_us = now(), .event = e, .sc = port_.sc(), .a = a, .b = b};
    trace_next_ = (trace_next_ + 1) % kTraceDepth;
    if (trace_count_ < kTraceDepth) {
        ++trace_count_;
    }
}

size_t LinkCable::trace(std::span<TraceEvent> out) const {
    const size_t n = std::min(out.size(), trace_count_);
    const size_t first = (trace_next_ + kTraceDepth - trace_count_) % kTraceDepth;
    const size_t skip = trace_count_ - n; // the oldest go when out is short
    for (size_t i = 0; i < n; ++i) {
        out[i] = trace_[(first + skip + i) % kTraceDepth];
    }
    return n;
}

void LinkCable::send(Kind kind, uint8_t byte, uint8_t arm) {
    if (!plugged_) {
        return;
    }
    const uint8_t msg[kMessageSize] = {kind, byte, arm};
    ++stats_.sent;
    if (send_) {
        send_(msg);
    }
}

void LinkCable::on_write(uint8_t sc, uint8_t sb) {
    if (armed(sc)) {
        if (!local_ready_) {
            // A new wait: the other side clocks this byte
            local_ready_ = true;
            local_byte_ = sb;
            ++local_arm_;
            waited_ = false;
            record(Event::Armed, sb, local_arm_);
            send(kReady, sb, local_arm_);
        } else if (sb != local_byte_) {
            // The same wait with a new byte
            local_byte_ = sb;
            record(Event::SbChanged, sb, local_arm_);
            send(kReady, sb, local_arm_);
        }
    } else if (local_ready_) {
        local_ready_ = false;
        record(Event::Disarmed, sb, local_arm_);
        send(kUnready, 0, local_arm_);
    }
    if ((sc & (kStart | kInternal)) == (kStart | kInternal)) {
        wait_since_ = -1; // a new transfer clocked here
        held_ = false;
        refreshed_ = false;
        if (sc & 0x02) {
            ++stats_.fast;
        }
        record(Event::ClockStarted, sb);
    }
}

void LinkCable::receive(std::span<const uint8_t> msg) {
    if (msg.size() < kMessageSize) {
        return;
    }
    const uint8_t byte = msg[1], arm = msg[2];
    peer_life_us_ = now();
    switch (msg[0]) {
    case kReady:
        if (consumed_valid_ && arm == consumed_arm_) {
            // An update (SB changed) to a wait we already clocked
            ++stats_.stale;
            record(Event::ReadyStale, byte, arm);
            break;
        }
        peer_ready_ = true;
        peer_byte_ = byte;
        peer_arm_ = arm;
        peer_seen_us_ = now();
        record(Event::ReadyIn, byte, arm);
        break;
    case kUnready:
        if (peer_ready_ && arm == peer_arm_) {
            peer_ready_ = false;
        }
        record(Event::UnreadyIn, byte, arm);
        break;
    case kClock:
    case kClockFast:
        clock_fast_ = msg[0] == kClockFast;
        if (clock_in_) {
            ++stats_.dropped; // two before one was applied: the first is lost
            record(Event::ClockDropped, clock_byte_, clock_arm_);
        }
        clock_in_ = true;
        clock_byte_ = byte;
        clock_arm_ = arm;
        record(Event::ClockIn, byte, arm);
        break;
    default:
        break;
    }
}

void LinkCable::pump() {
    const int64_t t = now();
    last_pump_ = t;
    pump_();
    ++stats_.pumps;
    stats_.pump_us += now() - t;
}

bool LinkCable::hold() {
    held_ = true;
    ++stats_.holds;
    const int64_t start = now();
    bool came = false;
    for (int i = 0; i < kHoldMaxPumps; ++i) {
        pump();
        if (peer_ready_ || !plugged_) {
            came = peer_ready_;
            break;
        }
        if (now() - start >= hold_cap()) {
            break;
        }
        if (yield_) {
            yield_();
        }
    }
    const int64_t took = now() - start;
    stats_.hold_us += took;
    stats_.hold_max_us = std::max(stats_.hold_max_us, took);
    budget_us_ -= took;
    if (!came) {
        ++stats_.hold_misses;
        hold_miss_us_ = now();
    }
    record(Event::Held, came ? 1 : 0, static_cast<uint8_t>(std::min<int64_t>(took / 1000, 255)));
    return came;
}

bool LinkCable::wait_for_clock() {
    waited_ = true;
    ++stats_.waits;
    const int64_t start = now();
    bool came = false;
    for (int i = 0; i < kHoldMaxPumps; ++i) {
        pump();
        if (clock_in_ || !plugged_) {
            came = clock_in_;
            break;
        }
        if (now() - start >= hold_cap()) {
            break;
        }
        if (yield_) {
            yield_();
        }
    }
    const int64_t took = now() - start;
    stats_.wait_us += took;
    stats_.wait_max_us = std::max(stats_.wait_max_us, took);
    budget_us_ -= took;
    if (!came) {
        ++stats_.wait_misses;
        wait_miss_us_ = now();
    }
    record(Event::Waited, came ? 1 : 0, static_cast<uint8_t>(std::min<int64_t>(took / 1000, 255)));
    return came;
}

void LinkCable::service() {
    // Armed mid-exchange: hold for the other's clock (see the header)
    if (pump_ && plugged_ && clock_fast_ && local_ready_ && !waited_ && !clock_in_ &&
        !peer_ready_ && armed(port_.sc()) && budget_us_ > 0 && clock_in_us_ >= 0 &&
        now() - clock_in_us_ < kHoldRecentUs &&
        (wait_miss_us_ < 0 || peer_life_us_ > wait_miss_us_)) {
        wait_for_clock();
    }
    if (pump_ && plugged_ && !clock_in_ &&
        (local_ready_ || (port_.clock_waiting() && !peer_ready_))) {
        const int64_t t = now();
        if (last_pump_ < 0 || t - last_pump_ >= kPumpIntervalUs) {
            pump();
        }
    }
    // A transfer clocked here is about to take the other's byte: hear the
    // latest first (see the header)
    if (pump_ && plugged_ && !refreshed_ && port_.clock_waiting()) {
        refreshed_ = true;
        pump();
    }
    // ... and waits for it during an exchange: hold emulation until it
    // comes (see the header)
    if (pump_ && plugged_ && !held_ && !peer_ready_ && port_.clock_waiting() && budget_us_ > 0 &&
        peer_seen_us_ >= 0 && now() - peer_seen_us_ < kHoldRecentUs &&
        (hold_miss_us_ < 0 || peer_life_us_ > hold_miss_us_)) {
        hold();
    }
    if (clock_in_) {
        clock_in_ = false;
        if (armed(port_.sc()) && local_ready_ && clock_arm_ == local_arm_) {
            // The other side clocked the byte we offered
            local_ready_ = false;
            ++stats_.clocked_in;
            hash(stats_.out_hash, local_byte_);
            hash(stats_.in_hash, clock_byte_);
            clock_in_us_ = now();
            record(Event::ClockApplied, clock_byte_, clock_arm_);
            port_.complete(clock_byte_);
        } else {
            // We disarmed (or armed again) before it arrived: the other side
            // got the byte of a wait that's over, and this one is lost, as
            // with two games that disagree on a real cable
            ++stats_.dropped;
            record(Event::ClockDropped, clock_byte_, local_arm_);
        }
    }
    if (!port_.clock_waiting()) {
        return;
    }
    if (peer_ready_) {
        peer_ready_ = false;
        consumed_valid_ = true;
        consumed_arm_ = peer_arm_;
        wait_since_ = -1;
        ++stats_.clocked;
        const uint8_t ours = port_.sb();
        hash(stats_.out_hash, ours);
        hash(stats_.in_hash, peer_byte_);
        record(Event::Clocked, ours, peer_byte_);
        send((port_.sc() & 0x02) ? kClockFast : kClock, ours, peer_arm_);
        port_.complete(peer_byte_);
        return;
    }
    if (!plugged_) {
        ++stats_.unanswered;
        record(Event::NoAnswer, port_.sb());
        port_.complete(0xFF);
        return;
    }
    const int64_t t = now();
    if (wait_since_ < 0) {
        wait_since_ = t;
    } else if (t - wait_since_ >= kNoAnswerUs) {
        wait_since_ = -1;
        ++stats_.unanswered;
        record(Event::NoAnswer, port_.sb());
        port_.complete(0xFF);
    }
}

void LinkCable::pace_frame() {
    begin_frame();
    const uint32_t before = paced_at_;
    paced_at_ = stats_.clocked_in;
    if (!pump_ || !plugged_ || !clock_fast_ || stats_.clocked_in != before || !local_ready_ ||
        !armed(port_.sc()) || clock_in_us_ < 0 || now() - clock_in_us_ >= kPaceRecentUs) {
        // A clock came this frame, no exchange to keep up with, or one on the
        // normal clock (see the header)
        return;
    }
    ++stats_.paces;
    const int64_t start = now();
    bool came = false;
    for (int i = 0; i < kHoldMaxPumps; ++i) {
        pump();
        service(); // applies a clock that arrived
        if (stats_.clocked_in != before) {
            came = true;
            break;
        }
        if (!plugged_ || !local_ready_ || now() - start >= std::min(kPaceMaxUs, budget_us_)) {
            break;
        }
        if (yield_) {
            yield_();
        }
    }
    paced_at_ = stats_.clocked_in;
    const int64_t took = now() - start;
    stats_.pace_us += took;
    budget_us_ -= took;
    if (!came) {
        ++stats_.pace_misses;
    }
    record(Event::Paced, came ? 1 : 0, static_cast<uint8_t>(std::min<int64_t>(took / 1000, 255)));
}

void LinkCable::unplug() {
    plugged_ = false;
    peer_seen_us_ = -1;
    peer_ready_ = false;
    consumed_valid_ = false;
    clock_in_ = false;
    local_ready_ = false;
    wait_since_ = -1;
}

void LinkCable::plug() {
    plugged_ = true;
    reset();
}

void LinkCable::reset() {
    clock_in_us_ = -1;
    peer_life_us_ = hold_miss_us_ = wait_miss_us_ = -1;
    clock_fast_ = false;
    peer_ready_ = false;
    peer_seen_us_ = -1;
    consumed_valid_ = false;
    clock_in_ = false;
    wait_since_ = -1;
    // Say again whether we're armed, so a new peer knows (as a new wait)
    if (armed(port_.sc())) {
        local_ready_ = true;
        local_byte_ = port_.sb();
        ++local_arm_;
        record(Event::Armed, local_byte_, local_arm_);
        send(kReady, local_byte_, local_arm_);
    } else {
        local_ready_ = false;
    }
}

} // namespace gbc
