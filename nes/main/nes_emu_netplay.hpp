#pragma once

// The NES app's copy of the firmware's emu_netplay.hpp (components/emu_host),
// in a namespace of its own: the host simulator links every app into the OS,
// which has its own emu::NetplayDriver. Kept in step with it by hand; it
// changes rarely.
//
// Emulator netplay: two units run the same ROM from the same power-on state,
// and game::InputSync hands both of them every player's pad for every frame
// (the firmware's docs/design/multiplayer.md, "Emulator netplay"). Usage:
// the firmware's components/emu_host/README.md.
//
//   - NetplayCore is what a core implements: identify the game, power on
//     from a seed, a region and save RAM, run exactly one frame with every
//     controller's pad, hash its state.
//   - NetplaySettings is the lobby settings blob the host fills in: the
//     game's content id, the region and a check of the save RAM, so both
//     units power on the same machine.
//   - NetplayDriver owns the InputSync and is what the app calls from loop()
//     instead of the core's own run function: it takes the local pad, steps
//     the frames InputSync allows (drawing only the last), reports hashes,
//     and says what the app should show.
//
// Portable: no System, link or radio. The driver reaches the link only
// through a game::SyncPort; packets that arrive go to receive() (or to
// sync().receive(), which LinkSyncPort calls). Nothing allocates.

#include <cstddef>
#include <cstdint>
#include <span>

#include "game/input_sync.hpp"

namespace nes_emu {

/// CRC-32 (IEEE 802.3, as zlib's crc32()). Pass a previous result as `crc`
/// to continue over more data.
uint32_t crc32(std::span<const uint8_t> data, uint32_t crc = 0);

/// A netplay pad record is InputSync's 2-byte input: the low 12 bits are the
/// core's buttons (NetplayCore::pad_bits()), the top 4 are reserved for
/// control bits (pause) and always zero for now.
inline constexpr uint16_t kNetplayButtonMask = 0x0FFF;
/// Controllers a NetplayCore may read
inline constexpr int kNetplayMaxControllers = game::kSyncMaxPlayers;

/// Everything a core's power-on depends on besides the ROM.
struct NetplayPowerOn {
    uint32_t seed = 0;  ///< the session seed: power-on RAM and anything random
    uint8_t region = 0; ///< core-defined machine variant (NES: 0 NTSC, 1 PAL)
    /// Battery RAM to start with, NetplayCore::save_ram_size() bytes; empty
    /// starts it zeroed. Only read during power_on().
    std::span<const uint8_t> save_ram{};
};

/// What an emulator core implements for netplay. Emulated state must be a
/// pure function of the ROM, power_on()'s arguments and the pads given to
/// each run_frame(): drawing, frame skip, how frames are bunched, the host's
/// timing and audio, and whatever ran before must not change it.
class NetplayCore {
  public:
    virtual ~NetplayCore() = default;

    /// Identifies the loaded game; units play together only when theirs are
    /// equal. NES: crc32() of the whole ROM file.
    virtual uint32_t content_id() const = 0;
    /// Controllers the machine reads (most players in a match), up to
    /// kNetplayMaxControllers
    virtual int controllers() const = 0;
    /// The local buttons (VIPER_BUTTON_* bits) as this core's pad record
    /// (low 12 bits)
    virtual uint16_t pad_bits(uint32_t buttons) const = 0;
    /// One emulated frame in microseconds for this region, or 0 if the core
    /// has no such region. Every unit runs frames at this pace
    /// (game::SyncStart::tick_us), so it must be the same number everywhere.
    virtual uint32_t frame_us(uint8_t region) const = 0;
    /// Bytes of battery RAM; NetplayPowerOn::save_ram is this or empty
    virtual size_t save_ram_size() const = 0;
    /// Power the machine on from nothing but `p` (and the ROM). Called again
    /// for a rematch. False if the game can't start.
    virtual bool power_on(const NetplayPowerOn &p) = 0;
    /// Run exactly one frame. pads[i] is controller i's record (controllers()
    /// of them, buttons only). draw: render and present this frame; false
    /// skips both, and changes nothing else. The core plays the frame's audio.
    virtual void run_frame(std::span<const uint16_t> pads, bool draw) = 0;
    /// A hash of the emulated state, compared between units every
    /// game::InputSync::kHashInterval frames. Need not be cheap enough for
    /// every frame.
    virtual uint32_t state_hash() = 0;
};

/// The settings blob the host puts in the lobby (LobbyConfig::settings and
/// set_settings()), and every unit passes to NetplayDriver::start(). The
/// lobby makes sure every unit got the same blob; the driver checks that it
/// fits this unit's game.
struct NetplaySettings {
    static constexpr uint8_t kVersion = 1;
    static constexpr size_t kEncodedSize = 10;

    uint32_t content_id = 0; ///< the host's NetplayCore::content_id()
    uint8_t region = 0;      ///< the host's choice; every unit powers on this one
    /// crc32() of the save RAM the host plays with (and sends), or 0 when the
    /// match starts with it zeroed
    uint32_t save_ram_crc = 0;

    /// For `core` in `region`, with this save RAM (empty: zeroed)
    static NetplaySettings for_core(const NetplayCore &core, uint8_t region,
                                    std::span<const uint8_t> save_ram = {});

    /// Little-endian: u8 version, u32 content id, u8 region, u32 save RAM
    /// crc. 0 if `out` is too small. An app may append bytes of its own.
    size_t encode(std::span<uint8_t> out) const;
    /// False if too short or another version; extra bytes are ignored
    static bool decode(std::span<const uint8_t> in, NetplaySettings &out);
};

/// Why NetplayDriver::start() refused. Nothing was powered on.
enum class NetplayRefusal : uint8_t {
    None,
    BadStart,        ///< the SyncStart isn't valid
    NotAPlayer,      ///< this unit's slot isn't one of the players
    TooManyPlayers,  ///< more players than the core has controllers
    InputSize,       ///< the SyncStart's input record isn't 2 bytes
    BadSettings,     ///< the settings blob doesn't decode
    ContentMismatch, ///< another game (the host's content id differs)
    BadRegion,       ///< the core has no such region
    TickMismatch,    ///< tick_us isn't the core's frame_us() for the region
    SaveRamMismatch, ///< the save RAM given isn't the host's (size or crc)
    PowerOnFailed,   ///< the core couldn't start the game
};

const char *to_string(NetplayRefusal r);

enum class NetplayStatus : uint8_t {
    Idle,     ///< not started
    Starting, ///< started; frame 0 isn't due yet
    Running,  ///< ran every frame that was due (possibly none this call)
    Waiting,  ///< a due frame lacks a player's pad (waiting_for)
    Lagging,  ///< waited on a player for InputSync::kLagUs or more: show "Waiting for <player>"
    PeerLeft, ///< another player left, quit or timed out (slot, end)
    HostLost, ///< this unit is out of the session: the host went or dropped it
    Stopped,  ///< stop() was called here
    Desynced, ///< state hashes differed at desync_frame (slot: whose)
};

const char *to_string(NetplayStatus s);

/// What NetplayDriver::step() returns: valid until the next step().
struct NetplayFrame {
    NetplayStatus status = NetplayStatus::Idle;
    uint8_t frames = 0;       ///< emulated frames run this call (0 to SyncFrame::kMaxTicks)
    uint32_t first_frame = 0; ///< number of the first of them
    bool drew = false;        ///< the last of them was drawn
    uint8_t waiting_for = 0;  ///< slot mask (Waiting, Lagging)
    uint8_t lagging = 0;      ///< slot mask (Lagging)
    /// PeerLeft: the player that went; Desynced: one whose hash differed
    uint8_t slot = game::kSyncNoSlot;
    game::SyncEnd end = game::SyncEnd::None;
    uint32_t desync_frame = 0;
    /// Until the next step() should run, on the session clock
    int64_t interval_us = game::InputSync::kDefaultTickUs;

    /// For onLoop()'s return value
    uint32_t interval_ms() const { return static_cast<uint32_t>((interval_us + 999) / 1000); }
    /// Nothing more will run: the match is over
    bool over() const {
        return status == NetplayStatus::PeerLeft || status == NetplayStatus::HostLost ||
               status == NetplayStatus::Stopped || status == NetplayStatus::Desynced;
    }
};

/// Runs a NetplayCore in lockstep with the other units. Controller i is the
/// i-th playing slot in slot order, so the host (slot 0) is controller 1 and
/// the first guest controller 2. Fixed size; nothing allocates.
class NetplayDriver {
  public:
    explicit NetplayDriver(NetplayCore &core)
        : core_(core) {}
    NetplayDriver(const NetplayDriver &) = delete;
    NetplayDriver &operator=(const NetplayDriver &) = delete;

    /// Check the Start against this unit's game and power the core on:
    /// `sync` and `settings` are the lobby's LobbyStart (sync and
    /// settings_view()), the same on every unit; `save_ram` is the host's
    /// battery RAM (empty when the settings say zeroed). `port` must outlive
    /// the match. Refused: nothing changed, and the reason says why.
    /// Restarting (a rematch) powers on again.
    NetplayRefusal start(game::SyncPort &port, const game::SyncStart &sync,
                         std::span<const uint8_t> settings, std::span<const uint8_t> save_ram = {});

    /// Queue this pad record (buttons only; control bits are masked off),
    /// run the frames InputSync allows (at most SyncFrame::kMaxTicks; only
    /// the last is drawn, subject to set_draw_interval()), report the state
    /// hash when due, and send. Over or idle: runs nothing.
    const NetplayFrame &step(uint16_t local_pad);

    /// A packet from the link (InputSync::kMessageType)
    void receive(uint8_t from_slot, std::span<const uint8_t> packet) {
        sync_.receive(from_slot, packet);
    }
    /// The InputSync, for LinkSyncPort(link, driver.sync())
    game::InputSync &sync() { return sync_; }
    const game::InputSync &sync() const { return sync_; }

    /// Leave the match here; the others hear at once (PeerLeft for them)
    void stop();

    /// Draw at most every `n` emulated frames (1, the default, draws the
    /// last frame of every step()). Local only: what's drawn never changes
    /// emulated state.
    void set_draw_interval(uint8_t n) { draw_interval_ = n ? n : 1; }

    const NetplayFrame &frame() const { return frame_; }
    NetplayStatus status() const { return frame_.status; }
    bool started() const { return sync_.started(); }
    /// The settings the match started with
    const NetplaySettings &settings() const { return settings_; }
    /// This unit's controller (0 is controller 1), or -1 before start
    int local_controller() const { return local_controller_; }
    /// The controller a slot plays, or -1
    int controller_of(uint8_t slot) const;
    /// The next frame to run (= frames run since start)
    uint32_t next_frame() const { return sync_.next_tick(); }

  private:
    NetplayCore &core_;
    game::InputSync sync_;
    NetplaySettings settings_{};
    NetplayFrame frame_{};
    /// slot_of_[i]: the slot playing controller i
    uint8_t slot_of_[kNetplayMaxControllers] = {};
    uint8_t controllers_ = 0;
    int local_controller_ = -1;
    uint8_t draw_interval_ = 1;
    uint32_t since_draw_ = 0; ///< frames run since the last drawn one
};

} // namespace nes_emu
