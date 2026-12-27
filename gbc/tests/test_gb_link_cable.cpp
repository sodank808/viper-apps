// gbc::LinkCable (gbc/main/gb_link_cable.hpp): two Game Boy
// serial ports joined over a reliable, ordered pipe with a delay, each a
// small model of the hardware (SB, SC, a timed transfer, the interrupt), on a
// clock the test moves. The real core on one end is in test_gbc.cpp.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <vector>

#include "gb_link_cable.hpp"

using gbc::LinkCable;

namespace {

int64_t g_now = 0;
int64_t now_us() { return g_now; }

/// A Game Boy's serial port as the hardware has it; the game's writes go
/// through write_sb()/write_sc(), and the cable is told as the core tells it
struct FakeGb final : gbc::SerialPort {
    static constexpr int64_t kTransferUs = 977; // 8 bits at 8192 Hz

    uint8_t sb_ = 0;
    uint8_t sc_ = 0;
    int64_t ends_at = -1; ///< a transfer this side clocks, timed
    LinkCable *cable = nullptr;
    std::vector<uint8_t> received; ///< SB after each transfer ended
    int interrupts = 0;

    uint8_t sb() const override { return sb_; }
    uint8_t sc() const override { return sc_; }
    bool clock_waiting() const override { return ends_at >= 0 && g_now >= ends_at; }
    void complete(uint8_t b) override {
        sb_ = b;
        sc_ &= 0x7F;
        ends_at = -1;
        received.push_back(b);
        ++interrupts;
    }

    void write_sb(uint8_t v) {
        sb_ = v;
        cable->on_write(sc_, sb_);
    }
    void write_sc(uint8_t v) {
        sc_ = v;
        ends_at = (v & 0x81) == 0x81 ? g_now + kTransferUs : -1;
        cable->on_write(sc_, sb_);
    }
    /// Arm on the external clock with `b`, as games do: SB, then SC
    void arm(uint8_t b) {
        write_sb(b);
        write_sc(0x80);
    }
    /// Clock `b` out
    void clock(uint8_t b) {
        write_sb(b);
        write_sc(0x81);
    }
    /// The same on the Color's fast clock
    void clock_fast(uint8_t b) {
        write_sb(b);
        write_sc(0x83);
    }
    bool busy() const { return sc_ & 0x80; }
};

/// Messages one way, delivered in order after `delay_us`
struct Pipe {
    int64_t delay_us = 3'000;
    std::deque<std::pair<int64_t, std::vector<uint8_t>>> q;
    LinkCable *to = nullptr;

    void push(std::span<const uint8_t> m) {
        q.emplace_back(g_now + delay_us, std::vector(m.begin(), m.end()));
    }
    void deliver() {
        while (!q.empty() && q.front().first <= g_now) {
            to->receive(q.front().second);
            q.pop_front();
        }
    }
};

struct Rig {
    FakeGb a, b;
    Pipe ab, ba;
    LinkCable ca{a, [this](auto m) { ab.push(m); }, now_us};
    LinkCable cb{b, [this](auto m) { ba.push(m); }, now_us};

    explicit Rig(int64_t delay_us = 3'000) {
        g_now = 1'000'000;
        a.cable = &ca;
        b.cable = &cb;
        ab.to = &cb;
        ba.to = &ca;
        ab.delay_us = ba.delay_us = delay_us;
    }
    /// Move the clock in 100 us steps (a scanline is 109 us), delivering and
    /// servicing both sides at each
    void run(int64_t us) {
        for (int64_t end = g_now + us; g_now < end;) {
            g_now += 100;
            ab.deliver();
            ba.deliver();
            ca.service();
            cb.service();
        }
    }
};

} // namespace

TEST_CASE("Link cable: a slave armed first gets the master's byte, and the master its",
          "[gbc][link-cable]") {
    Rig r;
    r.b.arm(0x42);
    r.run(10'000); // the ready reaches A
    REQUIRE(r.ca.peer_ready());
    r.a.clock(0x17);
    // The master finishes on its own time: the slave's byte was already here
    r.run(900);
    CHECK(r.a.busy());
    r.run(200);
    CHECK_FALSE(r.a.busy());
    CHECK(r.a.received == std::vector<uint8_t>{0x42});
    CHECK(r.a.interrupts == 1);
    // The slave's ends when the master's byte arrives
    CHECK(r.b.busy());
    r.run(3'100);
    CHECK_FALSE(r.b.busy());
    CHECK(r.b.received == std::vector<uint8_t>{0x17});
    CHECK(r.ca.stats().clocked == 1);
    CHECK(r.cb.stats().clocked_in == 1);
    CHECK_FALSE(r.ca.peer_ready()); // used up
}

TEST_CASE("Link cable: a master that clocks first waits for the slave", "[gbc][link-cable]") {
    Rig r;
    r.a.clock(0x99);
    r.run(20'000);
    CHECK(r.a.busy()); // still going, not 0xFF: under kNoAnswerUs
    r.b.arm(0x5A);
    r.run(10'000);
    CHECK(r.a.received == std::vector<uint8_t>{0x5A});
    CHECK(r.b.received == std::vector<uint8_t>{0x99});
    CHECK(r.ca.stats().unanswered == 0);
}

TEST_CASE("Link cable: no one on the other end reads 0xFF", "[gbc][link-cable]") {
    Rig r;
    r.a.clock(0x01);
    r.run(LinkCable::kNoAnswerUs + 2'000);
    CHECK(r.a.received == std::vector<uint8_t>{0xFF});
    CHECK(r.ca.stats().unanswered == 1);
    CHECK(r.b.received.empty());
    // Two masters at once: both read 0xFF, as on hardware
    r.a.clock(0x02);
    r.b.clock(0x03);
    r.run(LinkCable::kNoAnswerUs + 2'000);
    CHECK(r.a.received.back() == 0xFF);
    CHECK(r.b.received == std::vector<uint8_t>{0xFF});
}

TEST_CASE("Link cable: re-arming and disarming", "[gbc][link-cable]") {
    Rig r;
    SECTION("SB changed while armed: the master gets the new byte") {
        r.b.arm(0x10);
        r.b.write_sb(0x11);
        r.run(10'000);
        r.a.clock(0x20);
        r.run(10'000);
        CHECK(r.a.received == std::vector<uint8_t>{0x11});
        CHECK(r.b.received == std::vector<uint8_t>{0x20});
    }
    SECTION("a slave that disarms isn't clocked") {
        r.b.arm(0x10);
        r.run(10'000);
        r.b.write_sc(0x00);
        r.run(10'000);
        CHECK_FALSE(r.ca.peer_ready());
        r.a.clock(0x20);
        r.run(LinkCable::kNoAnswerUs + 2'000);
        CHECK(r.a.received == std::vector<uint8_t>{0xFF});
        CHECK(r.b.received.empty());
    }
    SECTION("a clock that arrives after the slave disarmed is dropped") {
        r.b.arm(0x10);
        r.run(10'000);
        r.a.clock(0x20);
        r.run(1'100);       // A took B's byte
        r.b.write_sc(0x00); // B gave up before A's byte arrived
        r.run(10'000);
        CHECK(r.a.received == std::vector<uint8_t>{0x10});
        CHECK(r.b.received.empty());
        CHECK(r.cb.stats().dropped == 1);
    }
    SECTION("unplugged, a master reads 0xFF at once and nothing is sent") {
        r.b.arm(0x10);
        r.run(10'000);
        r.ca.unplug();
        CHECK_FALSE(r.ca.peer_ready());
        const uint32_t sent = r.ca.stats().sent;
        r.a.clock(0x20);
        r.run(1'100);
        CHECK(r.a.received == std::vector<uint8_t>{0xFF});
        r.a.arm(0x30);
        CHECK(r.ca.stats().sent == sent);
        CHECK(r.b.received.empty());
        r.a.write_sc(0x00);
        r.ca.plug(); // and back: a new peer says again whether it's armed
        r.cb.reset();
        r.a.clock(0x21);
        r.run(10'000);
        CHECK(r.a.received.back() == 0x10);
        CHECK(r.b.received == std::vector<uint8_t>{0x21});
    }
    SECTION("reset forgets the other side and says again whether we're armed") {
        r.b.arm(0x33);
        r.run(10'000);
        REQUIRE(r.ca.peer_ready());
        r.ca.reset();
        CHECK_FALSE(r.ca.peer_ready());
        r.cb.reset(); // B is still armed: it tells A again
        r.run(10'000);
        CHECK(r.ca.peer_ready());
    }
}

TEST_CASE("Link cable: a long exchange in both directions arrives whole and in order",
          "[gbc][link-cable]") {
    const int64_t delay = GENERATE(as<int64_t>{}, 500, 3'000, 15'000);
    CAPTURE(delay);
    Rig r(delay);
    // A game's protocol: A clocks out i, B answers with i ^ 0xA5 on the next
    // transfer (it arms with its answer as soon as its last one ended)
    constexpr int kBytes = 200;
    int sent = 0;
    r.b.arm(0xA5 ^ 0);
    std::vector<uint8_t> want_a, want_b;
    int64_t started = g_now;
    while (r.b.received.size() < kBytes && g_now - started < 60'000'000) {
        if (!r.a.busy() && sent < kBytes) {
            r.a.clock(static_cast<uint8_t>(sent));
            want_b.push_back(static_cast<uint8_t>(sent));
            ++sent;
        }
        if (!r.b.busy() && !r.b.received.empty() && r.b.received.size() < kBytes) {
            r.b.arm(static_cast<uint8_t>(r.b.received.back() + 1) ^ 0xA5);
        }
        r.run(100);
    }
    r.run(LinkCable::kNoAnswerUs);
    REQUIRE(r.b.received.size() == kBytes);
    CHECK(r.b.received == want_b);
    for (int i = 0; i < kBytes; ++i) {
        want_a.push_back(static_cast<uint8_t>(i ^ 0xA5));
    }
    CHECK(r.a.received == want_a);
    CHECK(r.ca.stats().unanswered == 0);
    // About a round trip a byte
    const double ms_per_byte = (g_now - started) / 1000.0 / kBytes;
    INFO("ms per byte: " << ms_per_byte);
    CHECK(ms_per_byte < 2.0 * delay / 1000.0 + 2.0);
}

TEST_CASE("Link cable: each side's out hash is the other's in hash", "[gbc][link-cable]") {
    Rig r;
    for (uint8_t i = 0; i < 20; ++i) {
        r.b.arm(static_cast<uint8_t>(100 + i));
        r.run(5'000);
        r.a.clock(i);
        r.run(10'000);
    }
    CHECK(r.ca.stats().clocked == 20);
    CHECK(r.ca.stats().out_hash == r.cb.stats().in_hash);
    CHECK(r.ca.stats().in_hash == r.cb.stats().out_hash);
    CHECK(r.ca.stats().out_hash != r.ca.stats().in_hash);
}

TEST_CASE("Link cable: a wait is clocked once, and a clock for a wait that's over is dropped",
          "[gbc][link-cable]") {
    Rig r;
    SECTION("SB changed after the master took the byte: no second clock") {
        r.b.arm(0x10);
        r.run(10'000);
        r.a.clock(0x20);
        r.run(1'100);       // A took 0x10
        r.b.write_sb(0x11); // B changes its byte, still armed: an update to that wait
        r.run(10'000);
        CHECK(r.a.received == std::vector<uint8_t>{0x10});
        CHECK(r.b.received == std::vector<uint8_t>{0x20});
        CHECK(r.ca.stats().stale == 1);
        CHECK_FALSE(r.ca.peer_ready()); // not clocked again
        r.a.clock(0x21);
        r.run(LinkCable::kNoAnswerUs + 2'000);
        CHECK(r.a.received.back() == 0xFF); // B hadn't armed again
        CHECK(r.cb.stats().dropped == 0);
    }
    SECTION("re-armed before the clock arrived: the clock is dropped, the new wait stays") {
        r.b.arm(0x10);
        r.run(10'000);
        r.a.clock(0x20);
        r.run(1'100);       // A took 0x10 (wait 1)
        r.b.write_sc(0x00); // B gives up on wait 1
        r.b.arm(0x30);      // ... and arms again (wait 2) before the clock lands
        r.run(10'000);
        CHECK(r.b.received.empty());
        CHECK(r.cb.stats().dropped == 1);
        CHECK(r.b.busy()); // still waiting on wait 2
        r.a.clock(0x22);
        r.run(10'000);
        CHECK(r.a.received.back() == 0x30);
        CHECK(r.b.received == std::vector<uint8_t>{0x22});
    }
}

TEST_CASE("Link cable: the trace keeps the last events in order", "[gbc][link-cable]") {
    Rig r;
    r.b.arm(0x10);
    r.run(10'000);
    r.a.clock(0x20);
    r.run(10'000);
    std::array<LinkCable::TraceEvent, LinkCable::kTraceDepth> ev{};
    const size_t n = r.ca.trace(ev);
    REQUIRE(n == 3);
    CHECK(ev[0].event == LinkCable::Event::ReadyIn);
    CHECK(ev[0].a == 0x10);
    CHECK(ev[1].event == LinkCable::Event::ClockStarted);
    CHECK(ev[2].event == LinkCable::Event::Clocked);
    CHECK(ev[2].a == 0x20);
    CHECK(ev[2].b == 0x10);
    CHECK(ev[0].t_us <= ev[2].t_us);
    const size_t m = r.cb.trace(ev);
    REQUIRE(m == 3);
    CHECK(ev[0].event == LinkCable::Event::Armed);
    CHECK(ev[1].event == LinkCable::Event::ClockIn);
    CHECK(ev[2].event == LinkCable::Event::ClockApplied);
    // Wraps: only the newest kTraceDepth are kept
    for (int i = 0; i < 100; ++i) {
        r.b.arm(static_cast<uint8_t>(i));
        r.run(5'000);
        r.a.clock(0);
        r.run(5'000);
    }
    CHECK(r.ca.trace(ev) == LinkCable::kTraceDepth);
    CHECK(ev[LinkCable::kTraceDepth - 1].event == LinkCable::Event::Clocked);
    CHECK(ev[LinkCable::kTraceDepth - 1].b == 99);
    std::array<LinkCable::TraceEvent, 2> two{};
    CHECK(r.ca.trace(two) == 2);
    CHECK(two[1].b == 99); // the newest
}

TEST_CASE("Link cable: a master is held for the other's byte during an exchange",
          "[gbc][link-cable]") {
    g_now = 1'000'000;
    FakeGb a, b;
    Pipe ab, ba;
    bool b_answers = true;
    uint8_t next = 1;
    LinkCable cb(
        b, [&](auto m) { ba.push(m); }, now_us);
    // A's pump is the link (and B's whole unit) moving on while A is held
    LinkCable ca(
        a, [&](auto m) { ab.push(m); }, now_us,
        [&] {
            g_now += 250;
            ab.deliver();
            ba.deliver();
            cb.service();
            if (b_answers && !b.busy()) {
                b.arm(next++);
            }
        });
    a.cable = &ca;
    b.cable = &cb;
    ab.to = &cb;
    ba.to = &ca;
    auto step = [&](int64_t us) { // A emulating, unheld
        for (int64_t end = g_now + us; g_now < end;) {
            g_now += 100;
            ab.deliver();
            ba.deliver();
            ca.service();
            cb.service();
        }
    };

    SECTION("the first transfer isn't held: nobody has armed yet") {
        a.clock(0x10);
        step(1'100);
        CHECK(ca.stats().holds == 0);
        CHECK(a.busy());
    }

    SECTION("during an exchange") {
        b.arm(next++);
        step(10'000);
        REQUIRE(ca.peer_ready());
        a.clock(0x10);
        step(1'100); // B's byte was here: no hold
        REQUIRE(a.received.size() == 1);
        CHECK(ca.stats().holds == 0);

        SECTION("held: the next byte arrives within one service(), as the game sees it") {
            a.clock(0x11);
            g_now += 1'000; // its time is up; B's next ready is still on the way
            ca.service();
            CHECK(a.received.size() == 2);
            CHECK_FALSE(a.busy());
            CHECK(ca.stats().holds == 1);
            CHECK(ca.stats().hold_misses == 0);
            CHECK(ca.stats().hold_max_us >= 3'000); // a clock and a ready across the delay
            CHECK(ca.stats().hold_max_us < LinkCable::kHoldMaxUs);
            // A burst: every byte held, none missed, all in order
            for (uint8_t i = 0; i < 20; ++i) {
                ca.begin_frame(); // a frame each, as the app runs them
                a.clock(static_cast<uint8_t>(0x20 + i));
                g_now += 1'000;
                ca.service();
            }
            CHECK(a.received.size() == 22);
            CHECK(ca.stats().hold_misses == 0);
            step(10'000);
            CHECK(b.received.size() == 22);
            CHECK(ca.stats().out_hash == cb.stats().in_hash);
            CHECK(ca.stats().in_hash == cb.stats().out_hash);
        }

        SECTION("a hold that runs out leaves the transfer waiting, then 0xFF") {
            b_answers = false;
            a.clock(0x11);
            g_now += 1'000;
            ca.service();
            CHECK(ca.stats().holds == 1);
            CHECK(ca.stats().hold_misses == 1);
            CHECK(a.busy()); // still waiting, unheld
            step(LinkCable::kNoAnswerUs + 2'000);
            CHECK(a.received.back() == 0xFF);
            CHECK(ca.stats().holds == 1); // held once per transfer
        }
    }
}

TEST_CASE("Link cable: a master hears the other side's latest before taking its byte",
          "[gbc][link-cable]") {
    // Mario Tennis on two Proto1s: the slave armed with 0x40, then 2 ms
    // later wrote 0xC0, disarmed and armed again. The master's ready for the
    // first wait sat in its queue; it took 0x40, its clock reached a wait
    // that was over, and the games parted.
    g_now = 1'000'000;
    FakeGb a, b;
    Pipe ab, ba;
    LinkCable cb(
        b, [&](auto m) { ba.push(m); }, now_us);
    // What reaches A arrives only when A pumps (or polls between frames)
    LinkCable ca(
        a, [&](auto m) { ab.push(m); }, now_us, [&] { ba.deliver(); });
    a.cable = &ca;
    b.cable = &cb;
    ab.to = &cb;
    ba.to = &ca;

    b.arm(0x40);
    g_now += 5'000;
    ba.deliver(); // A's poll between frames
    REQUIRE(ca.peer_ready());
    b.write_sb(0xC0); // the game changes its mind
    b.write_sc(0x00);
    b.arm(0xC0);
    g_now += 5'000; // those are on A's side of the air now, unread
    a.clock(0x11);
    g_now += 1'000;
    ca.service();
    CHECK(a.received == std::vector<uint8_t>{0xC0});
    for (int i = 0; i < 100; ++i) {
        g_now += 100;
        ab.deliver();
        cb.service();
    }
    CHECK(b.received == std::vector<uint8_t>{0x11});
    CHECK(cb.stats().dropped == 0);
    CHECK(ca.stats().out_hash == cb.stats().in_hash);
    CHECK(ca.stats().in_hash == cb.stats().out_hash);
}

TEST_CASE("Link cable: an armed side waits a frame for the other's clock during an exchange",
          "[gbc][link-cable]") {
    g_now = 1'000'000;
    FakeGb a, b;
    Pipe ab, ba;
    bool a_clocks = true;
    uint8_t next = 0;
    LinkCable ca(
        a, [&](auto m) { ab.push(m); }, now_us);
    auto a_side = [&] { // A's unit: delivers, and clocks a byte when B's ready is in
        ba.deliver();
        ca.service();
        if (a_clocks && !a.busy() && ca.peer_ready()) {
            a.clock_fast(next++);
        }
    };
    // B's pump is the link moving on (and A's whole unit with it)
    LinkCable cb(
        b, [&](auto m) { ba.push(m); }, now_us,
        [&] {
            g_now += 250;
            ab.deliver();
            a_side();
        });
    a.cable = &ca;
    b.cable = &cb;
    ab.to = &cb;
    ba.to = &ca;
    auto frame = [&](int64_t us) { // both units emulating, unpaced
        for (int64_t end = g_now + us; g_now < end;) {
            g_now += 100;
            ab.deliver();
            a_side();
            cb.service();
            if (!b.busy()) {
                b.arm(0x40);
            }
        }
    };

    SECTION("no exchange yet: no waiting") {
        b.arm(0x40);
        cb.pace_frame();
        CHECK(cb.stats().paces == 0);
    }
    SECTION("mid-exchange") {
        b.arm(0x40);
        frame(20'000); // bytes crossing
        REQUIRE(cb.stats().clocked_in > 0);
        cb.pace_frame(); // a clock came this frame: no wait
        CHECK(cb.stats().paces == 0);
        // A slows down: no clock in B's next frame (B, armed, is held for one
        // that doesn't come), so before its next frame B waits for one
        a_clocks = false;
        frame(60'000);
        cb.pace_frame(); // settles a byte that was on its way, or waits in vain
        const uint32_t got = cb.stats().clocked_in;
        const uint32_t paces0 = cb.stats().paces, misses0 = cb.stats().pace_misses;
        a_clocks = true;
        cb.pace_frame();
        CHECK(cb.stats().paces == paces0 + 1);
        CHECK(cb.stats().pace_misses == misses0);
        CHECK(cb.stats().clocked_in == got + 1);
        // A stops for good: the wait runs out at kPaceMaxUs
        a_clocks = false;
        frame(60'000);
        const uint32_t misses1 = cb.stats().pace_misses;
        const int64_t t0 = g_now;
        cb.pace_frame();
        CHECK(cb.stats().pace_misses == misses1 + 1);
        CHECK(g_now - t0 >= LinkCable::kPaceMaxUs);
        // ... and after kPaceRecentUs with no clock there's nothing to keep up with
        frame(LinkCable::kPaceRecentUs);
        const uint32_t paces = cb.stats().paces;
        cb.pace_frame();
        cb.pace_frame();
        CHECK(cb.stats().paces == paces);
    }
}

TEST_CASE("Link cable: an armed side is held for the other's clock during an exchange",
          "[gbc][link-cable]") {
    g_now = 1'000'000;
    FakeGb a, b;
    Pipe ab, ba;
    bool a_clocks = true;
    uint8_t next = 0;
    LinkCable ca(
        a, [&](auto m) { ab.push(m); }, now_us);
    auto a_side = [&] {
        ba.deliver();
        ca.service();
        if (a_clocks && !a.busy() && ca.peer_ready()) {
            a.clock_fast(next++);
        }
    };
    LinkCable cb(
        b, [&](auto m) { ba.push(m); }, now_us,
        [&] {
            g_now += 250;
            ab.deliver();
            a_side();
        });
    a.cable = &ca;
    b.cable = &cb;
    ab.to = &cb;
    ba.to = &ca;

    // Not mid-exchange: arming doesn't hold
    b.arm(0x40);
    cb.service();
    CHECK(cb.stats().waits == 0);
    // The first byte comes the unheld way
    for (int i = 0; i < 100 && b.received.empty(); ++i) {
        g_now += 100;
        ab.deliver();
        a_side();
        cb.service();
    }
    REQUIRE(b.received.size() == 1);
    // Mid-exchange: B arms again and is held until A's clock, inside one
    // service() (no emulated time passes for B's game, as on a cable)
    b.arm(0x41);
    cb.service();
    CHECK(cb.stats().waits == 1);
    CHECK(cb.stats().wait_misses == 0);
    CHECK(b.received.size() == 2);
    CHECK_FALSE(b.busy());
    // A stops clocking: the hold runs out at kHoldMaxUs, once per wait
    a_clocks = false;
    b.arm(0x42);
    const int64_t t0 = g_now;
    cb.service();
    CHECK(cb.stats().waits == 2);
    CHECK(cb.stats().wait_misses == 1);
    CHECK(g_now - t0 >= LinkCable::kHoldMaxUs);
    CHECK(b.busy());
    cb.service();
    CHECK(cb.stats().waits == 2);
}

TEST_CASE("Link cable: holds can't pile up", "[gbc][link-cable]") {
    // A Proto1 hung 5 s (task watchdog): its game, waiting for a clock that
    // wasn't coming, armed again every 1.5 ms of its own time, and each new
    // wait was held 40 ms
    g_now = 1'000'000;
    FakeGb a, b;
    Pipe ab, ba;
    bool a_clocks = true;
    LinkCable ca(
        a, [&](auto m) { ab.push(m); }, now_us);
    auto a_side = [&] {
        ba.deliver();
        ca.service();
        if (a_clocks && !a.busy() && ca.peer_ready()) {
            a.clock_fast(0x11);
        }
    };
    int pumps = 0;
    LinkCable cb(
        b, [&](auto m) { ba.push(m); }, now_us,
        [&] {
            ++pumps;
            g_now += 250;
            ab.deliver();
            a_side();
        });
    a.cable = &ca;
    b.cable = &cb;
    ab.to = &cb;
    ba.to = &ca;
    // Mid-exchange: B has had a clock
    b.arm(0x40);
    for (int i = 0; i < 100 && b.received.empty(); ++i) {
        g_now += 100;
        ab.deliver();
        a_side();
        cb.service();
    }
    REQUIRE(b.received.size() == 1);
    a_clocks = false; // A's game stops clocking

    SECTION("a game re-arming after a missed hold isn't held again") {
        cb.begin_frame();
        b.arm(0x41);
        cb.service(); // held, runs out
        CHECK(cb.stats().wait_misses == 1);
        const int64_t t0 = g_now;
        for (int i = 0; i < 50; ++i) { // gives up, arms again, many times a frame
            b.write_sc(0x00);
            b.arm(static_cast<uint8_t>(0x42 + i));
            cb.service();
        }
        CHECK(cb.stats().waits == 1);
        CHECK(g_now - t0 < 50 * 1'000); // pumps only, no more holds
        // Once the other side shows life, it may hold again
        a.arm(0x99);
        for (int i = 0; i < 100 && !cb.peer_ready(); ++i) {
            g_now += 100;
            ab.deliver();
        }
        a.write_sc(0x00); // ... and stops waiting
        for (int i = 0; i < 100 && cb.peer_ready(); ++i) {
            g_now += 100;
            ab.deliver();
        }
        b.write_sc(0x00);
        b.arm(0x70);
        cb.service();
        CHECK(cb.stats().waits == 2);
    }
    SECTION("no hold for a clock while the other side is armed too") {
        a.arm(0x99); // both waiting on each other: nobody will clock
        for (int i = 0; i < 100 && !cb.peer_ready(); ++i) {
            g_now += 100;
            ab.deliver();
        }
        REQUIRE(cb.peer_ready());
        b.arm(0x41);
        cb.service();
        CHECK(cb.stats().waits == 0);
    }
    SECTION("a frame's holds stop at its budget") {
        cb.begin_frame();
        const int64_t t0 = g_now;
        for (int i = 0; i < 10; ++i) {
            // Each wait a fresh one, with life from A between (so the miss
            // rule doesn't stop them): only the budget does
            b.write_sc(0x00);
            b.arm(static_cast<uint8_t>(0x50 + i));
            a.arm(0x10);
            a.write_sc(0x00);
            for (int k = 0; k < 40; ++k) {
                g_now += 100;
                ab.deliver();
            }
            cb.service();
        }
        CHECK(g_now - t0 <= LinkCable::kFrameBudgetUs + 10 * 4'000 + 2 * LinkCable::kHoldMaxUs);
        CHECK(cb.stats().wait_us <= LinkCable::kFrameBudgetUs + 1'000);
        cb.begin_frame(); // the next frame may hold again
        const uint32_t waits = cb.stats().waits;
        b.write_sc(0x00);
        b.arm(0x7F);
        a.arm(0x10);
        a.write_sc(0x00);
        for (int k = 0; k < 40; ++k) {
            g_now += 100;
            ab.deliver();
        }
        cb.service();
        CHECK(cb.stats().waits == waits + 1);
    }
}

TEST_CASE("Link cable: on the normal clock an armed side isn't held", "[gbc][link-cable]") {
    // Tetris: the waiting game arms right after each byte and plays on until
    // the next comes, two frames later; holding it there ran it at 15 fps
    g_now = 1'000'000;
    FakeGb a, b;
    Pipe ab, ba;
    LinkCable ca(
        a, [&](auto m) { ab.push(m); }, now_us);
    LinkCable cb(
        b, [&](auto m) { ba.push(m); }, now_us,
        [&] {
            g_now += 250;
            ab.deliver();
            ba.deliver();
            ca.service();
        });
    a.cable = &ca;
    b.cable = &cb;
    ab.to = &cb;
    ba.to = &ca;
    auto run = [&](int64_t us) {
        for (int64_t end = g_now + us; g_now < end;) {
            g_now += 100;
            ab.deliver();
            ba.deliver();
            ca.service();
            cb.service();
        }
    };
    for (uint8_t i = 0; i < 10; ++i) {
        cb.begin_frame();
        b.arm(i);
        run(5'000);
        if (!a.busy()) {
            a.clock(0x20); // the normal clock
        }
        run(30'000);
    }
    CHECK(b.received.size() == 10);
    CHECK(cb.stats().waits == 0);
    // ... nor paced: a byte every other frame is the game's own pace
    run(5'000);
    b.arm(0x30);
    cb.pace_frame();
    cb.pace_frame();
    CHECK(cb.stats().paces == 0);
}
