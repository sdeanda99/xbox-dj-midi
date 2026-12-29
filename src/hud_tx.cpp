#include "hud_tx.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>

#include <cstdio>
#include <cstring>

namespace xboxdj {

HudTx::HudTx() {
    fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ < 0) return; // broadcaster is optional; MIDI path never depends on it
    ::fcntl(fd_, F_SETFL, O_NONBLOCK);
}

HudTx::~HudTx() {
    if (fd_ >= 0) ::close(fd_);
}

void HudTx::send(const std::string& json) {
    if (fd_ < 0) return;
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(static_cast<std::uint16_t>(kHudPort));
    ::inet_pton(AF_INET, kHudHost, &dst.sin_addr);
    // Fire-and-forget: EAGAIN / ECONNREFUSED (loopback UDP with no listener)
    // are all fine — the HUD simply is not there this frame.
    (void)::sendto(fd_, json.data(), json.size(), 0,
                   reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
}

void HudTx::tick(const Mapper& mapper, bool gamepad_ok, const char* flash,
                 unsigned long long now_ms) {
    const Node& f = mapper.focused_node();
    const int value = f.knob ? mapper.knob_value(f.channel, f.cc) : 0;
    const int pct = value * 100 / 127;
    const int xfade = mapper.knob_value(2, 8);

    // Timed event window: a fresh mapper event (event_seq changed) is echoed
    // for ~700 ms, then the "event" field goes back to "".
    if (mapper.event_seq() != seen_event_seq_) {
        seen_event_seq_ = mapper.event_seq();
        if (!mapper.last_event().empty()) {
            event_ = mapper.last_event();
            event_until_ms_ = now_ms + kHudEventWindowMs;
        }
    }
    const bool event_active = now_ms < event_until_ms_;

    // Dynamic neighbor labels; CROSSFADER up resolves through Mapper::up_of.
    auto label_of = [](NodeId n) -> const char* {
        return n == kNodeNone ? "" : kNodes[n].label;
    };
    const char* up = label_of(mapper.up_of(f.id));
    const char* down = label_of(mapper.neighbor(f.id, 2, +1));
    const char* left = label_of(mapper.neighbor(f.id, 1, -1));
    const char* right = label_of(mapper.neighbor(f.id, 1, +1));

    char json[1024];
    std::snprintf(json, sizeof(json),
                  "{\"connected\":%s,\"deck\":%d,\"id\":\"%s\",\"label\":\"%s\","
                  "\"kind\":\"%s\",\"value\":%d,\"pct\":%d,\"xfade\":%d,"
                  "\"x_loop\":%s,\"lib_mode\":%s,\"lib_stage\":%d,\"lib_deck\":%d,"
                  "\"scratch\":%d,\"ovr_deck\":%d,"
                  "\"vol_swap\":%s,\"d1_vol\":%d,\"d2_vol\":%d,"
                  "\"flash\":\"%s\",\"event\":\"%s\","
                  "\"up\":\"%s\",\"down\":\"%s\",\"left\":\"%s\",\"right\":\"%s\"}",
                  gamepad_ok ? "true" : "false", mapper.active_deck(),
                  node_id_str(f.id), f.label,
                  f.knob ? "knob" : "btn", value, pct, xfade,
                  mapper.x_held() ? "true" : "false",
                  mapper.library_mode() ? "true" : "false",
                  mapper.library_stage(), mapper.library_target_deck(),
                  mapper.scratch_deck(), mapper.override_deck(),
                  mapper.vol_swap_active() ? "true" : "false",
                  mapper.knob_value(0, 7) * 100 / 127,
                  mapper.knob_value(1, 7) * 100 / 127,
                  flash ? flash : "",
                  event_active ? event_.c_str() : "",
                  up, down, left, right);

    const std::string payload{json};
    if (payload != last_ || now_ms - last_send_ms_ >= kHudHeartbeatMs) {
        last_ = payload;
        last_send_ms_ = now_ms;
        send(payload);
    }
}

} // namespace xboxdj
