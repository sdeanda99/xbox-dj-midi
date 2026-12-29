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
    const int ch = mapper.focused_channel();
    const int value = f.knob ? mapper.knob_value(ch, f.cc) : 0;
    const int pct = value * 100 / 127;
    const int xfade = mapper.knob_value(2, 8);
    const std::string fid = mapper.focused_id_str();
    const std::string flabel = mapper.focused_label();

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

    const int lb_d = mapper.lb_deck();
    const int rb_d = mapper.rb_deck();
    const int lb_vol = mapper.knob_value(deck_to_channel(lb_d), 7) * 100 / 127;
    const int rb_vol = mapper.knob_value(deck_to_channel(rb_d), 7) * 100 / 127;
    const int dual_l_deck = mapper.dual_swap_left_deck() != 0 ? mapper.dual_swap_left_deck() : lb_d;
    const int dual_r_deck = mapper.dual_swap_right_deck() != 0 ? mapper.dual_swap_right_deck() : rb_d;
    const int dual_cc = mapper.dual_swap_cc();
    const int dual_val_cc = dual_cc != 0 ? dual_cc : 7;
    const int dual_left = mapper.knob_value(deck_to_channel(dual_l_deck), dual_val_cc) * 100 / 127;
    const int dual_right = mapper.knob_value(deck_to_channel(dual_r_deck), dual_val_cc) * 100 / 127;

    char json[1280];
    std::snprintf(json, sizeof(json),
                  "{\"mode\":\"1p\",\"connected\":%s,\"deck\":%d,\"id\":\"%s\",\"label\":\"%s\","
                  "\"kind\":\"%s\",\"value\":%d,\"pct\":%d,\"xfade\":%d,"
                  "\"x_loop\":%s,\"lib_mode\":%s,\"lib_stage\":%d,\"lib_deck\":%d,"
                  "\"scratch\":%d,\"ovr_deck\":%d,"
                  "\"vol_swap\":%s,\"dual_cc\":%d,\"dual_left\":%d,\"dual_right\":%d,"
                  "\"dual_l_deck\":%d,\"dual_r_deck\":%d,"
                  "\"four_deck\":%s,\"left_deck\":%d,\"right_deck\":%d,"
                  "\"lb_deck\":%d,\"rb_deck\":%d,\"lb_vol\":%d,\"rb_vol\":%d,"
                  "\"d1_vol\":%d,\"d2_vol\":%d,"
                  "\"flash\":\"%s\",\"event\":\"%s\","
                  "\"up\":\"%s\",\"down\":\"%s\",\"left\":\"%s\",\"right\":\"%s\"}",
                  gamepad_ok ? "true" : "false", mapper.active_deck(),
                  fid.c_str(), flabel.c_str(),
                  f.knob ? "knob" : "btn", value, pct, xfade,
                  mapper.x_held() ? "true" : "false",
                  mapper.library_mode() ? "true" : "false",
                  mapper.library_stage(), mapper.library_target_deck(),
                  mapper.scratch_deck(), mapper.override_deck(),
                  mapper.vol_swap_active() ? "true" : "false",
                  dual_cc, dual_left, dual_right,
                  dual_l_deck, dual_r_deck,
                  mapper.is_1p_4deck() ? "true" : "false",
                  mapper.left_deck(), mapper.right_deck(),
                  lb_d, rb_d, lb_vol, rb_vol,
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

void HudTx::tick_2p(const Mapper& p1, bool p1_ok, const char* p1_flash,
                    const Mapper& p2, bool p2_ok, const char* p2_flash,
                    unsigned long long now_ms) {
    const Node& f1 = p1.focused_node();
    const int ch1 = p1.focused_channel();
    const int val1 = f1.knob ? p1.knob_value(ch1, f1.cc) : 0;
    const int pct1 = val1 * 100 / 127;
    const int xfade = p1.knob_value(2, 8);
    const std::string id1 = p1.focused_id_str();
    const std::string lbl1 = p1.focused_label();

    if (p1.event_seq() != seen_event_seq_) {
        seen_event_seq_ = p1.event_seq();
        if (!p1.last_event().empty()) {
            event_ = p1.last_event();
            event_until_ms_ = now_ms + kHudEventWindowMs;
        }
    }
    const bool ev1_active = now_ms < event_until_ms_;

    const Node& f2 = p2.focused_node();
    const int ch2 = p2.focused_channel();
    const int val2 = f2.knob ? p2.knob_value(ch2, f2.cc) : 0;
    const int pct2 = val2 * 100 / 127;
    const std::string id2 = p2.focused_id_str();
    const std::string lbl2 = p2.focused_label();

    if (p2.event_seq() != seen_event_seq2_) {
        seen_event_seq2_ = p2.event_seq();
        if (!p2.last_event().empty()) {
            event2_ = p2.last_event();
            event2_until_ms_ = now_ms + kHudEventWindowMs;
        }
    }
    const bool ev2_active = now_ms < event2_until_ms_;

    const int p1_lb = p1.lb_deck(), p1_rb = p1.rb_deck();
    const int p1_lb_vol = p1.knob_value(deck_to_channel(p1_lb), 7) * 100 / 127;
    const int p1_rb_vol = p1.knob_value(deck_to_channel(p1_rb), 7) * 100 / 127;
    const int p1_dual_l_deck = p1.dual_swap_left_deck() != 0 ? p1.dual_swap_left_deck() : p1_lb;
    const int p1_dual_r_deck = p1.dual_swap_right_deck() != 0 ? p1.dual_swap_right_deck() : p1_rb;
    const int p1_dual_cc = p1.dual_swap_cc();
    const int p1_dual_val_cc = p1_dual_cc != 0 ? p1_dual_cc : 7;
    const int p1_dual_left = p1.knob_value(deck_to_channel(p1_dual_l_deck), p1_dual_val_cc) * 100 / 127;
    const int p1_dual_right = p1.knob_value(deck_to_channel(p1_dual_r_deck), p1_dual_val_cc) * 100 / 127;
    const int p2_lb = p2.lb_deck(), p2_rb = p2.rb_deck();
    const int p2_lb_vol = p2.knob_value(deck_to_channel(p2_lb), 7) * 100 / 127;
    const int p2_rb_vol = p2.knob_value(deck_to_channel(p2_rb), 7) * 100 / 127;
    const int p2_dual_l_deck = p2.dual_swap_left_deck() != 0 ? p2.dual_swap_left_deck() : p2_lb;
    const int p2_dual_r_deck = p2.dual_swap_right_deck() != 0 ? p2.dual_swap_right_deck() : p2_rb;
    const int p2_dual_cc = p2.dual_swap_cc();
    const int p2_dual_val_cc = p2_dual_cc != 0 ? p2_dual_cc : 7;
    const int p2_dual_left = p2.knob_value(deck_to_channel(p2_dual_l_deck), p2_dual_val_cc) * 100 / 127;
    const int p2_dual_right = p2.knob_value(deck_to_channel(p2_dual_r_deck), p2_dual_val_cc) * 100 / 127;

    char json[2048];
    std::snprintf(json, sizeof(json),
                  "{\"mode\":\"2p\",\"connected\":%s,\"deck\":%d,\"id\":\"%s\",\"label\":\"%s\","
                  "\"kind\":\"%s\",\"value\":%d,\"pct\":%d,\"xfade\":%d,"
                  "\"x_loop\":%s,\"lib_mode\":%s,\"lib_stage\":%d,\"lib_deck\":%d,"
                  "\"scratch\":%d,\"ovr_deck\":%d,"
                  "\"vol_swap\":%s,\"dual_cc\":%d,\"dual_left\":%d,\"dual_right\":%d,"
                  "\"dual_l_deck\":%d,\"dual_r_deck\":%d,"
                  "\"lb_deck\":%d,\"rb_deck\":%d,\"lb_vol\":%d,\"rb_vol\":%d,"
                  "\"d1_vol\":%d,\"d2_vol\":%d,"
                  "\"flash\":\"%s\",\"event\":\"%s\","
                  "\"p2\":{\"connected\":%s,\"deck\":%d,\"id\":\"%s\",\"label\":\"%s\","
                  "\"kind\":\"%s\",\"value\":%d,\"pct\":%d,"
                  "\"x_loop\":%s,\"lib_mode\":%s,\"lib_stage\":%d,\"lib_deck\":%d,"
                  "\"scratch\":%d,\"ovr_deck\":%d,"
                  "\"vol_swap\":%s,\"dual_cc\":%d,\"dual_left\":%d,\"dual_right\":%d,"
                  "\"dual_l_deck\":%d,\"dual_r_deck\":%d,"
                  "\"lb_deck\":%d,\"rb_deck\":%d,\"lb_vol\":%d,\"rb_vol\":%d,"
                  "\"flash\":\"%s\",\"event\":\"%s\"}}",
                  p1_ok ? "true" : "false", p1.active_deck(),
                  id1.c_str(), lbl1.c_str(),
                  f1.knob ? "knob" : "btn", val1, pct1, xfade,
                  p1.x_held() ? "true" : "false",
                  p1.library_mode() ? "true" : "false",
                  p1.library_stage(), p1.library_target_deck(),
                  p1.scratch_deck(), p1.override_deck(),
                  p1.vol_swap_active() ? "true" : "false",
                  p1_dual_cc, p1_dual_left, p1_dual_right,
                  p1_dual_l_deck, p1_dual_r_deck,
                  p1_lb, p1_rb, p1_lb_vol, p1_rb_vol,
                  p1.knob_value(0, 7) * 100 / 127,
                  p2.knob_value(1, 7) * 100 / 127,
                  p1_flash ? p1_flash : "",
                  ev1_active ? event_.c_str() : "",
                  p2_ok ? "true" : "false", p2.active_deck(),
                  id2.c_str(), lbl2.c_str(),
                  f2.knob ? "knob" : "btn", val2, pct2,
                  p2.x_held() ? "true" : "false",
                  p2.library_mode() ? "true" : "false",
                  p2.library_stage(), p2.library_target_deck(),
                  p2.scratch_deck(), p2.override_deck(),
                  p2.vol_swap_active() ? "true" : "false",
                  p2_dual_cc, p2_dual_left, p2_dual_right,
                  p2_dual_l_deck, p2_dual_r_deck,
                  p2_lb, p2_rb, p2_lb_vol, p2_rb_vol,
                  p2_flash ? p2_flash : "",
                  ev2_active ? event2_.c_str() : "");

    const std::string payload{json};
    if (payload != last_ || now_ms - last_send_ms_ >= kHudHeartbeatMs) {
        last_ = payload;
        last_send_ms_ = now_ms;
        send(payload);
    }
}

} // namespace xboxdj
