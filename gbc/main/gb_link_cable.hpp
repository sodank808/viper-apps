#pragma once

// The Game Boy link cable over link play (docs/plans/gbc_link_cable.md; the
// GBC app's README has how it's used). Each unit runs only its own Game
// Boy; this carries its serial port's bytes to the other unit's, over a
// reliable, ordered channel the app provides.
//
// On hardware the Game Boy driving the clock (the master, SC = 0x81) gets
// the other's SB about a millisecond after it starts. Over the radio a round
// trip is longer, so the side waiting on the clock (the slave, SC = 0x80)
// sends its byte as soon as it's armed ("ready"). A master whose transfer
// has run its time then usually has that byte already and finishes without
// waiting; its own byte goes the other way ("clock") and ends the slave's
// transfer when it arrives. A master that finds no one ready keeps its
// transfer going (SC bit 7 set, emulation running, the game waiting on the
// interrupt as it would for a slow cable) until a ready arrives, or reads
// 0xFF after kNoAnswerUs, as with nothing plugged in.
//
// Holding the master: a game on the Color's fast clock (SC bit 1, about 30 us
// a byte) sends bursts with tight timeouts, which a radio round trip a byte
// can't meet if emulation runs on while it waits. So while a transfer this
// side clocks waits for the other's byte, and the other side has been armed
// lately (an exchange is under way), service() holds: it pumps the link
// until the byte comes, up to kHoldMaxUs, with emulation stopped, so the
// game sees the transfer end on time. A burst slows that unit's frames
// instead of breaking the game. A master with no one there (nobody armed
// for kHoldRecentUs) isn't held: it waits as before and reads 0xFF.
//
// Pacing the slave: two Game Boys on a cable run in step, so a game that
// sends a byte a frame expects one a frame. Here each unit keeps its own
// pace, and a clocking unit that runs slower (Mario Tennis's master ran at
// 46-52 fps against its partner's 60) delivers fewer bytes than the waiting
// game's frames expect, and it gives up. So the app calls pace_frame() before
// each frame: during a fast-clock exchange (a fast clock in the last
// kPaceRecentUs), a side that is armed and got no clock since the last frame
// pumps the link until one comes, up to kPaceMaxUs, so it runs no faster than
// the other. Not on the normal clock: Tetris sends a byte every other frame,
// and pacing it to one a frame ran the waiting unit at 30 fps.
//
// Holding the slave: the same for the side waiting on the clock, on the
// fast clock only (the other side's clocks say which). Mario
// Tennis's slave arms, and if no clock comes within about 1.5 ms of its own
// time it changes its byte to $C0, starts over, and the two games end up
// both waiting. On a cable the clock comes in microseconds. So mid-exchange
// (a fast clock in the last kHoldRecentUs) a side that has just armed holds,
// pumping the link, until the clock arrives, up to kHoldMaxUs. Not on the
// normal clock: a game like Tetris arms right after each byte and plays on
// until the next comes, two frames later, and holding it there ran it at 15
// fps.
//
// Limits on holding, from a host that hung for 5 s (task watchdog): its
// game, waiting for a clock that wasn't coming, gave up and armed again
// every 1.5 ms of its own time, and each new wait was held 40 ms. So: no
// hold for a clock while the other side is armed too (nobody will clock);
// after a hold runs out, none again until the other side shows life (a
// ready, unready or clock arriving); and holds, waits and pacing together
// take at most kFrameBudgetUs a frame (begin_frame(), or pace_frame(), starts
// a frame's budget).
//
// Before a master takes the other side's byte it pumps the link once, so it
// takes the latest: a game may arm, then change its byte or arm again a
// moment later (Mario Tennis does, 2 ms apart), and a ready that sat a frame
// in the radio's queue is already out of date.
//
// Each time this side arms it numbers the wait (an arm id), and a ready, its
// updates (SB written while armed) and the clock that answers it all carry
// it: a master clocks one wait once, however many updates follow, and a
// clock for a wait the game has since given up is dropped rather than
// ending a later one.
//
// Portable: no gnuboy, link or radio. The core implements SerialPort; the app
// sends what `send` is given and passes what arrives to receive().

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace gbc {

/// The local Game Boy's serial port, as the cable sees it
class SerialPort {
  public:
    virtual ~SerialPort() = default;
    virtual uint8_t sb() const = 0;
    virtual uint8_t sc() const = 0;
    /// A transfer this Game Boy clocks has run its time and waits for the
    /// other side's byte
    virtual bool clock_waiting() const = 0;
    /// End the transfer (either side's) with `received` in SB, SC bit 7
    /// cleared and the serial interrupt raised
    virtual void complete(uint8_t received) = 0;
};

class LinkCable {
  public:
    /// Message kinds (the first byte; the second is the serial byte, the
    /// third the arm id of the wait it's about)
    enum Kind : uint8_t {
        kReady = 1,     ///< armed on the external clock, with this SB (again: SB changed)
        kUnready = 2,   ///< not armed any more
        kClock = 3,     ///< clocked your ready byte out; here's mine
        kClockFast = 4, ///< the same, on the Color's fast clock (SC bit 1)
    };
    static constexpr size_t kMessageSize = 3;
    /// The link message type the cable's messages go in (reliable). From
    /// the range Messenger keeps for system layers: the lobby is 0xE0,
    /// InputSync 0xE1.
    static constexpr uint8_t kMessageType = 0xE2;
    /// A master that finds no one ready reads 0xFF after this long, while
    /// the other unit is plugged in. Long enough for a ready lost on the air
    /// to be sent again (the reliable channel's retransmit timeout is 30 to
    /// 250 ms): reading 0xFF in the middle of a game's exchange would break
    /// it, while a game probing for a partner only probes more slowly.
    static constexpr int64_t kNoAnswerUs = 250'000;
    /// While waiting on the other side, pump the link at most this often.
    /// On a Proto1 at 1 ms the clocking unit fell to 46 fps during a
    /// transfer burst; stats().pump_us says what the pumps cost.
    static constexpr int64_t kPumpIntervalUs = 3'000;
    /// The longest one hold lasts; after it the transfer waits as unheld
    static constexpr int64_t kHoldMaxUs = 40'000;
    /// Hold only if the other side was armed this recently
    static constexpr int64_t kHoldRecentUs = 500'000;
    /// Holding, waiting and pacing take at most this long a frame
    static constexpr int64_t kFrameBudgetUs = 50'000;
    /// pace_frame(): pace only if a clock came this recently
    static constexpr int64_t kPaceRecentUs = 250'000;
    /// ... and wait at most this long for the next
    static constexpr int64_t kPaceMaxUs = 25'000;
    /// Pumps a hold makes at most (when the clock doesn't move, as in tests)
    static constexpr int kHoldMaxPumps = 400;
    /// Events kept for trace(), the newest last
    static constexpr size_t kTraceDepth = 64;

    struct Stats {
        uint32_t clocked = 0;    ///< transfers this side clocked that got the other's byte
        uint32_t clocked_in = 0; ///< transfers the other side clocked into this one
        uint32_t unanswered = 0; ///< clocked here, nobody ready: read 0xFF
        uint32_t dropped = 0;    ///< a clock arrived when this side wasn't armed
        uint32_t sent = 0;       ///< messages sent
        /// FNV-1a of the bytes this Game Boy gave the other, and of those it
        /// got from it, in order (0xFF from no one not counted). One unit's
        /// out is the other's in when every byte crossed.
        uint32_t out_hash = 2166136261u;
        uint32_t in_hash = 2166136261u;
        uint32_t stale = 0;       ///< readies for a wait already clocked, ignored
        uint32_t pumps = 0;       ///< pump() calls
        int64_t pump_us = 0;      ///< time spent in them
        uint32_t fast = 0;        ///< transfers clocked here on the fast clock (SC bit 1)
        uint32_t holds = 0;       ///< times emulation was held for the other's byte
        uint32_t hold_misses = 0; ///< holds that ran out (kHoldMaxUs) without it
        int64_t hold_us = 0;      ///< time held in all
        int64_t hold_max_us = 0;  ///< the longest hold
        uint32_t paces = 0;       ///< frames that waited for the other's clock
        uint32_t pace_misses = 0; ///< ... that ran out (kPaceMaxUs) without it
        int64_t pace_us = 0;      ///< time waited in all
        uint32_t waits = 0;       ///< times an armed side was held for the other's clock
        uint32_t wait_misses = 0; ///< ... that ran out (kHoldMaxUs) without it
        int64_t wait_us = 0;      ///< time held in all
        int64_t wait_max_us = 0;  ///< the longest
    };

    /// What trace() records
    enum class Event : uint8_t {
        Armed,        ///< the game armed: a, SB; b, its arm id
        SbChanged,    ///< SB written while armed: a, SB
        Disarmed,     ///< the game cleared SC bit 7 or started clocking
        ClockStarted, ///< the game started a transfer it clocks: a, SB
        ReadyIn,      ///< the other side armed: a, its byte; b, its arm id
        ReadyStale,   ///< a ready for a wait already clocked: ignored
        UnreadyIn,    ///< the other side disarmed: b, its arm id
        ClockIn,      ///< the other side clocked our wait: a, its byte; b, the arm id
        ClockApplied, ///< ... and our transfer ended with it
        ClockDropped, ///< ... but that wait was over (SC now, our arm id in b)
        Clocked,      ///< our transfer got the other's byte: a, ours; b, theirs
        NoAnswer,     ///< our transfer read 0xFF: nobody armed
        Held,         ///< held for the other's byte: a, 1 if it came; b, ms (255 at most)
        Paced,        ///< a frame waited for the other's clock: a, 1 if it came; b, ms
        Waited,       ///< armed, held for the other's clock: a, 1 if it came; b, ms
    };
    struct TraceEvent {
        int64_t t_us = 0;
        Event event = Event::Armed;
        uint8_t sc = 0; ///< SC when it happened
        uint8_t a = 0;
        uint8_t b = 0;
    };
    static const char *to_string(Event e);

    using Send = std::function<void(std::span<const uint8_t>)>;
    using Pump = std::function<void()>;
    using Yield = std::function<void()>;
    using Clock = int64_t (*)();

    /// `send` delivers a message reliably and in order to the other unit;
    /// `now_us` is the time the no-answer wait is measured in. `pump`,
    /// optional, receives from the link (messages arriving go to receive());
    /// service() calls it while this side waits on the other (armed, or a
    /// clocked transfer without the other's byte), so a byte needn't wait
    /// for the next frame's poll. Holding the master needs `pump`; `yield`,
    /// optional, runs between a hold's pumps (on a device, give the radio's
    /// task a tick).
    LinkCable(SerialPort &port, Send send, Clock now_us, Pump pump = {}, Yield yield = {});

    /// The game wrote SC or SB (the core calls this after the write)
    void on_write(uint8_t sc, uint8_t sb);
    /// A message from the other unit
    void receive(std::span<const uint8_t> msg);
    /// Finish what can be finished: a clock that arrived, a transfer this
    /// side clocks. The core calls it often while emulating (every scanline);
    /// cheap when nothing is happening.
    void service();
    /// Forget everything about the other side (a new peer) and say again
    /// whether we're armed. A transfer this side clocks then waits for a
    /// ready as usual.
    void reset();
    /// The other unit left: nothing is at the far end. Transfers this side
    /// clocks read 0xFF as soon as they've run their time, as with no cable,
    /// and nothing more is sent. plug() undoes it (and reset()s).
    void unplug();
    void plug();
    bool plugged() const { return plugged_; }

    const Stats &stats() const { return stats_; }
    /// The other side is armed (its last ready not yet clocked out)
    bool peer_ready() const { return peer_ready_; }
    /// The arm id of the other side's wait (valid while peer_ready())
    uint8_t peer_arm() const { return peer_arm_; }
    /// Before each frame (emulation stopped): start the frame's budget
    /// (begin_frame()), then keep this side no faster than the other during
    /// an exchange (see the header)
    void pace_frame();
    /// Start a frame's budget for holding (pace_frame() does it)
    void begin_frame() { budget_us_ = kFrameBudgetUs; }
    /// Transfers that went wrong: dropped clocks and unanswered ones. The app
    /// dumps trace() when it goes up.
    uint32_t anomalies() const { return stats_.dropped + stats_.unanswered; }
    /// The last kTraceDepth events, oldest first, into `out`; how many
    size_t trace(std::span<TraceEvent> out) const;

  private:
    void send(Kind kind, uint8_t byte, uint8_t arm);
    void pump();
    /// Hold for the other side's byte; true if it came
    bool hold();
    /// Armed: hold for the other side's clock; true if it came
    bool wait_for_clock();
    void record(Event e, uint8_t a = 0, uint8_t b = 0);
    int64_t now() const { return now_us_ ? now_us_() : 0; }

    SerialPort &port_;
    Send send_;
    Clock now_us_;
    Pump pump_;
    Yield yield_;
    int64_t last_pump_ = -1;
    int64_t peer_seen_us_ = -1;          ///< when the other side last armed
    bool held_ = false;                  ///< this transfer was held already
    bool refreshed_ = false;             ///< this transfer pumped before taking the byte
    int64_t clock_in_us_ = -1;           ///< when a clock last ended our wait
    bool waited_ = false;                ///< this wait (arm) was held already
    bool clock_fast_ = false;            ///< the other side's last clock was on the fast clock
    int64_t budget_us_ = kFrameBudgetUs; ///< holding left this frame
    int64_t peer_life_us_ = -1;          ///< when anything last came from the other side
    int64_t hold_miss_us_ = -1;          ///< when a hold for a byte last ran out
    int64_t wait_miss_us_ = -1;          ///< when a hold for a clock last ran out
    /// The longest the next hold may last: kHoldMaxUs, or what's left of
    /// the frame's budget
    int64_t hold_cap() const { return std::min(kHoldMaxUs, budget_us_); }
    uint32_t paced_at_ = 0;    ///< stats_.clocked_in at the last pace_frame()
    bool local_ready_ = false; ///< told the other side we're armed
    uint8_t local_byte_ = 0;   ///< with this SB
    uint8_t local_arm_ = 0;    ///< this wait's arm id
    bool peer_ready_ = false;
    uint8_t peer_byte_ = 0;
    uint8_t peer_arm_ = 0;
    bool consumed_valid_ = false; ///< we've clocked a wait of the other side's
    uint8_t consumed_arm_ = 0;    ///< ... this one
    bool clock_in_ = false;       ///< a clock arrived; service() applies it
    uint8_t clock_byte_ = 0;
    uint8_t clock_arm_ = 0;
    std::array<TraceEvent, kTraceDepth> trace_{};
    size_t trace_next_ = 0;
    size_t trace_count_ = 0;
    int64_t wait_since_ = -1; ///< when this side's clocked transfer started waiting
    bool plugged_ = true;
    Stats stats_{};
};

} // namespace gbc
