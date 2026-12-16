#include "hud_tx.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

namespace xboxdj {

HudTx::HudTx() {
    fd_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd_ < 0) return; // broadcaster is optional; MIDI path never depends on it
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

    // Dynamic neighbor labels; CROSSFADER up resolves through Mapper::up_of.
    auto label_of = [&mapper](NodeId n) -> const char* {
        return n == kNodeNone ? "" : kNodes[n].label;
    };
    const char* up = label_of(mapper.up_of(f.id));
    const char* down = label_of(mapper.neighbor(f.id, 2, +1));
    const char* left = label_of(mapper.neighbor(f.id, 1, -1));
    const char* right = label_of(mapper.neighbor(f.id, 1, +1));

    char json[512];
    std::snprintf(json, sizeof(json),
                  "{\"connected\":%s,\"deck\":%d,\"label\":\"%s\",\"kind\":\"%s\","
                  "\"value\":%d,\"pct\":%d,\"xfade\":%d,\"x_loop\":%s,\"flash\":\"%s\","
                  "\"up\":\"%s\",\"down\":\"%s\",\"left\":\"%s\",\"right\":\"%s\"}",
                  gamepad_ok ? "true" : "false", mapper.active_deck(), f.label,
                  f.knob ? "knob" : "btn", value, pct, xfade,
                  mapper.x_held() ? "true" : "false", flash ? flash : "",
                  up, down, left, right);

    const std::string payload{json};
    if (payload != last_ || now_ms - last_send_ms_ >= kHudHeartbeatMs) {
        last_ = payload;
        last_send_ms_ = now_ms;
        send(payload);
    }
}

} // namespace xboxdj
