// Fire-and-forget UDP state broadcaster for the xbox-dj-hud overlay.
// Pushes a compact single-line JSON snapshot to 127.0.0.1:45821 whenever the
// mapper state changes, plus a ~1 Hz heartbeat. Non-blocking SOCK_DGRAM: if no
// HUD is listening the sends are silently dropped (ECONNREFUSED on loopback
// UDP is ignored) — zero impact on the MIDI path.
#pragma once
#include <string>
#include "mapper.hpp"

namespace xboxdj {

constexpr const char* kHudHost = "127.0.0.1";
constexpr int kHudPort = 45821;
constexpr unsigned long long kHudHeartbeatMs = 1000;

class HudTx {
public:
    HudTx();
    ~HudTx();
    HudTx(const HudTx&) = delete;
    HudTx& operator=(const HudTx&) = delete;

    // Builds the snapshot for `mapper` and sends it when the payload changed
    // or the heartbeat interval elapsed. now_ms: monotonic milliseconds.
    // gamepad_ok: a controller is connected. flash: held-face-button name
    // ("A"/"B"/"X"/"Y") or "" when none is held.
    void tick(const Mapper& mapper, bool gamepad_ok, const char* flash,
              unsigned long long now_ms);

private:
    int fd_ = -1;
    std::string last_;
    unsigned long long last_send_ms_ = 0;
    void send(const std::string& json);
};

} // namespace xboxdj
