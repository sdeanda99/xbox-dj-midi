// Fire-and-forget UDP state broadcaster for the xbox-dj-hud overlay.
// Pushes a compact single-line JSON snapshot to 127.0.0.1:45821 whenever the
// mapper state changes, plus a ~1 Hz heartbeat. Non-blocking SOCK_DGRAM: if no
// HUD is listening the sends are silently dropped (ECONNREFUSED on loopback
// UDP is ignored) — zero impact on the MIDI path.
#pragma once
#include <cstdint>
#include <string>
#include "mapper.hpp"

namespace xboxdj {

constexpr const char* kHudHost = "127.0.0.1";
constexpr int kHudPort = 45821;
constexpr unsigned long long kHudHeartbeatMs = 1000;
// High-level events ("RESET D1", "CLR HC1" ...) stay visible this long.
constexpr unsigned long long kHudEventWindowMs = 700;

class HudTx {
public:
    HudTx();
    ~HudTx();
    HudTx(const HudTx&) = delete;
    HudTx& operator=(const HudTx&) = delete;

    // Single-player snapshot (1P 2-Deck or 4-Deck mode).
    void tick(const Mapper& mapper, bool gamepad_ok, const char* flash,
              unsigned long long now_ms);

    // Dual-player B2B snapshot (2P mode): top-level fields carry P1 (backward
    // compatible), plus "mode":"2p" and "p2":{...} for Player 2.
    void tick_2p(const Mapper& p1, bool p1_ok, const char* p1_flash,
                 const Mapper& p2, bool p2_ok, const char* p2_flash,
                 unsigned long long now_ms);

private:
    int fd_ = -1;
    std::string last_;
    unsigned long long last_send_ms_ = 0;
    // Timed event tracking per player: event_seq() detects fresh events;
    // the last one is echoed in "event" for ~700 ms, then cleared.
    std::uint64_t seen_event_seq_ = 0;
    std::string event_;
    unsigned long long event_until_ms_ = 0;
    std::uint64_t seen_event_seq2_ = 0;
    std::string event2_;
    unsigned long long event2_until_ms_ = 0;
    void send(const std::string& json);
};

} // namespace xboxdj
