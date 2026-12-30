// xbox-dj-midi: SDL3 Xbox DJ controller -> ALSA Sequencer MIDI translator for Mixxx.
// Spatial Console v3.7: 45-node LateNight graph HUD, always-on left-stick nav,
// right-stick knobs, bumper-hold override, cue-play latch, vinyl scratch,
// Start library mode, LB/RB tap mirror jumps, LB+RB+RStick dual-volume swap,
// X+B/X+A drop-cut combos, LB+RB+R3 deck reset (keeps Gain & Rate, Sync off),
// UDP state broadcast for the xbox-dj-hud Wayland overlay.
#include "mapper.hpp"
#include "midi_out.hpp"
#include "usb_probe.hpp"
#include "hud_tx.hpp"
#include <SDL3/SDL.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <fcntl.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Spatial-console self-test (src/self_test.cpp): deterministic synthetic input
// covering every v3.3 rule and all 37 graph nodes, emitted on the real ALSA port.
int run_self_test(int delay_ms, int wait_subscriber_ms);

#ifdef __APPLE__
#define XBOXDJ_MTIME_NSEC(st) ((st).st_mtimespec.tv_nsec)
#else
#define XBOXDJ_MTIME_NSEC(st) ((st).st_mtim.tv_nsec)
#endif

namespace {
std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop.store(true); }
void install_signal_handlers() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
}
// ---------------------------------------------------------------------------
// SDL3 gamepad -> GamepadInput
// ---------------------------------------------------------------------------
float norm_stick(Sint16 raw) {
    // SDL3 stick axes: -32768..32767 (up/left negative).
    float v = static_cast<float>(raw) / 32767.0f;
    if (v < -1.0f) v = -1.0f;
    if (v > 1.0f) v = 1.0f;
    return v;
}
float norm_trigger(Sint16 raw) {
    // SDL3 trigger axes: 0..32767.
    float v = static_cast<float>(raw) / 32767.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    return v;
}
void read_gamepad(SDL_Gamepad* gp, xboxdj::GamepadInput& in) {
    // SDL names face buttons by position. A pad in Nintendo Switch mode sends
    // its A on the right and its X on top, so follow the reported labels there;
    // otherwise A/B and X/Y arrive swapped.
    const bool nintendo = SDL_GetGamepadButtonLabel(gp, SDL_GAMEPAD_BUTTON_SOUTH) ==
                          SDL_GAMEPAD_BUTTON_LABEL_B;
    in.a = SDL_GetGamepadButton(gp, nintendo ? SDL_GAMEPAD_BUTTON_EAST : SDL_GAMEPAD_BUTTON_SOUTH);
    in.b = SDL_GetGamepadButton(gp, nintendo ? SDL_GAMEPAD_BUTTON_SOUTH : SDL_GAMEPAD_BUTTON_EAST);
    in.x = SDL_GetGamepadButton(gp, nintendo ? SDL_GAMEPAD_BUTTON_NORTH : SDL_GAMEPAD_BUTTON_WEST);
    in.y = SDL_GetGamepadButton(gp, nintendo ? SDL_GAMEPAD_BUTTON_WEST : SDL_GAMEPAD_BUTTON_NORTH);
    in.rb = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    in.lb = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    in.start = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_START);
    in.back = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_BACK);
    in.l3 = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    in.r3 = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    in.dpad_up = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_UP);
    in.dpad_down = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    in.dpad_left = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    in.dpad_right = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    in.leftx = norm_stick(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTX));
    in.lefty = norm_stick(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFTY));
    in.rightx = norm_stick(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHTX));
    in.righty = norm_stick(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHTY));
    in.lt = norm_trigger(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    in.rt = norm_trigger(SDL_GetGamepadAxis(gp, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
}

// EasySMX X15 sim telemetry (UDP 127.0.0.1:45822). Buttons and axes use the
// sim's wire names. m1/m2 are not mapper buttons: a press also asserts the
// button named by remap (default m1=dpad_left, m2=dpad_right). +ly/+ry is
// down, which is already the SDL stick sign. A real SDL gamepad, when one
// is open, still wins over this feed.
bool* sim_button(xboxdj::GamepadInput& in, std::string_view name) {
    if (name == "a") return &in.a;
    if (name == "b") return &in.b;
    if (name == "x") return &in.x;
    if (name == "y") return &in.y;
    if (name == "lb") return &in.lb;
    if (name == "rb") return &in.rb;
    if (name == "back") return &in.back;
    if (name == "start") return &in.start;
    if (name == "l3") return &in.l3;
    if (name == "r3") return &in.r3;
    if (name == "dpad_up") return &in.dpad_up;
    if (name == "dpad_down") return &in.dpad_down;
    if (name == "dpad_left") return &in.dpad_left;
    if (name == "dpad_right") return &in.dpad_right;
    return nullptr;
}
float* sim_axis(xboxdj::GamepadInput& in, std::string_view name) {
    if (name == "lx") return &in.leftx;
    if (name == "ly") return &in.lefty;
    if (name == "rx") return &in.rightx;
    if (name == "ry") return &in.righty;
    if (name == "lt") return &in.lt;
    if (name == "rt") return &in.rt;
    return nullptr;
}
// Copy the {...} that follows "key": . Returns false if the key is absent.
bool sim_object(const std::string& json, const char* key, std::string& body) {
    const std::string pat = std::string("\"") + key + "\":";
    const auto at = json.find(pat);
    if (at == std::string::npos) return false;
    const char* p = json.c_str() + at + pat.size();
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '{') return false;
    const char* start = p;
    int depth = 0;
    for (; *p != '\0'; ++p) {
        if (*p == '{') ++depth;
        else if (*p == '}') {
            if (--depth == 0) {
                body.assign(start + 1, p); // inside the braces
                return true;
            }
        }
    }
    return false;
}
void sim_apply_buttons(const std::string& body, xboxdj::GamepadInput& in,
                       bool& m1, bool& m2) {
    const char* p = body.c_str();
    while (*p != '\0') {
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const char* key = ++p;
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const std::string_view name(key, static_cast<std::size_t>(p - key));
        ++p;
        while (*p == ' ' || *p == ':' || *p == '\t') ++p;
        const bool down = *p == '1' || *p == 't'; // 1 or true
        if (name == "m1") m1 = down;
        else if (name == "m2") m2 = down;
        else if (bool* field = sim_button(in, name)) *field = down;
        while (*p != '\0' && *p != ',' && *p != '}') ++p;
    }
}
void sim_apply_axes(const std::string& body, xboxdj::GamepadInput& in) {
    const char* p = body.c_str();
    while (*p != '\0') {
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const char* key = ++p;
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const std::string_view name(key, static_cast<std::size_t>(p - key));
        ++p;
        while (*p == ' ' || *p == ':' || *p == '\t') ++p;
        char* end = nullptr;
        const float v = std::strtof(p, &end);
        if (end != p) {
            if (float* field = sim_axis(in, name)) *field = v;
            p = end;
        }
        while (*p != '\0' && *p != ',' && *p != '}') ++p;
    }
}
void sim_apply_remap(const std::string& body, std::string& m1_to, std::string& m2_to) {
    const char* p = body.c_str();
    while (*p != '\0') {
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const char* key = ++p;
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const std::string_view name(key, static_cast<std::size_t>(p - key));
        ++p;
        while (*p != '\0' && *p != '"') ++p;
        if (*p == '\0') break;
        const char* val = ++p;
        while (*p != '\0' && *p != '"') ++p;
        const std::string target(val, static_cast<std::size_t>(p - val));
        if (name == "m1" && !target.empty()) m1_to = target;
        else if (name == "m2" && !target.empty()) m2_to = target;
        if (*p == '"') ++p;
    }
}
bool sim_parse(const std::string& json, xboxdj::GamepadInput& in, bool& connected) {
    in = xboxdj::GamepadInput{};
    const auto cpos = json.find("\"connected\":");
    if (cpos == std::string::npos) return false;
    const char* c = json.c_str() + cpos + std::strlen("\"connected\":");
    while (*c == ' ') ++c;
    connected = std::strncmp(c, "true", 4) == 0;
    std::string body;
    bool m1 = false, m2 = false;
    if (sim_object(json, "buttons", body)) sim_apply_buttons(body, in, m1, m2);
    if (sim_object(json, "axes", body)) sim_apply_axes(body, in);
    std::string m1_to = "dpad_left";
    std::string m2_to = "dpad_right";
    if (sim_object(json, "remap", body)) sim_apply_remap(body, m1_to, m2_to);
    if (m1) {
        if (bool* field = sim_button(in, m1_to)) *field = true;
    }
    if (m2) {
        if (bool* field = sim_button(in, m2_to)) *field = true;
    }
    return true;
}

struct SimUdp {
    int fd = -1;
    xboxdj::GamepadInput in{};
    bool connected = false;
    bool fresh = false;
    Uint64 last_ms = 0;
    bool open(const std::string& host, int port, std::string& err) {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) { err = "socket"; return false; }
        ::fcntl(fd, F_SETFL, O_NONBLOCK);
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        int yes = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<std::uint16_t>(port));
        if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
            err = "bad sim host";
            ::close(fd);
            fd = -1;
            return false;
        }
        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            err = std::string("bind ") + host + ":" + std::to_string(port) + " " + std::strerror(errno);
            ::close(fd);
            fd = -1;
            return false;
        }
        return true;
    }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    void drain() {
        if (fd < 0) return;
        char buf[8192];
        for (;;) {
            const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
            if (n < 0) break;
            buf[n] = '\0';
            xboxdj::GamepadInput next;
            bool conn = false;
            if (sim_parse(std::string(buf, static_cast<std::size_t>(n)), next, conn)) {
                in = next;
                connected = conn;
                fresh = true;
                last_ms = SDL_GetTicks();
            }
        }
    }
    // Heartbeat is 100 ms. Treat silence longer than this as no controller.
    bool live() const {
        return fresh && connected && SDL_GetTicks() - last_ms < 500;
    }
};
// ---------------------------------------------------------------------------
// Dashboard (Spatial Console v3.7: 45-node LateNight graph)
// ---------------------------------------------------------------------------
struct EventLog {
    std::vector<std::string> lines; // chronological, oldest first
    void push(const std::string& s) {
        lines.push_back(s);
        if (lines.size() > 5) lines.erase(lines.begin()); // last 5
    }
};

// Visual group stacks: the four console columns of the LateNight layout.
constexpr xboxdj::NodeId kDeck1Stack[] = {
    xboxdj::D1_START, xboxdj::D1_CUE, xboxdj::D1_PLAY,
    xboxdj::D1_HC1, xboxdj::D1_HC2, xboxdj::D1_HC3, xboxdj::D1_HC4,
    xboxdj::D1_HC5, xboxdj::D1_HC6, xboxdj::D1_HC7, xboxdj::D1_HC8,
    xboxdj::D1_SYNC, xboxdj::D1_RATE};
constexpr xboxdj::NodeId kMiddleStack[] = {
    xboxdj::D1_EQ_HIGH, xboxdj::D1_EQ_MID, xboxdj::D1_EQ_LOW, xboxdj::D1_FILTER,
    xboxdj::D1_GAIN, xboxdj::D1_PFL, xboxdj::D1_VOL, xboxdj::CROSSFADER,
    xboxdj::D2_PFL, xboxdj::D2_GAIN, xboxdj::D2_VOL, xboxdj::D2_EQ_HIGH,
    xboxdj::D2_EQ_MID, xboxdj::D2_EQ_LOW, xboxdj::D2_FILTER};
constexpr xboxdj::NodeId kMasterStack[] = {
    xboxdj::MASTER_MAIN, xboxdj::MASTER_BAL, xboxdj::MASTER_HEAD, xboxdj::MASTER_HMIX};
constexpr xboxdj::NodeId kDeck2Stack[] = {
    xboxdj::D2_START, xboxdj::D2_CUE, xboxdj::D2_PLAY,
    xboxdj::D2_HC1, xboxdj::D2_HC2, xboxdj::D2_HC3, xboxdj::D2_HC4,
    xboxdj::D2_HC5, xboxdj::D2_HC6, xboxdj::D2_HC7, xboxdj::D2_HC8,
    xboxdj::D2_SYNC, xboxdj::D2_RATE};
constexpr int kStackRows = 15; // tallest group (middle column)

constexpr int kChipWidth = 16; // "[" + label(10) + " " + val(3) + "]"
// One node chip: [Label D1  64%] or [Cue D1    ●]. Exactly 16 display columns.
void draw_chip(xboxdj::NodeId id, bool focused, const xboxdj::Mapper& mapper) {
    const xboxdj::Node& n = xboxdj::kNodes[id];
    char val[8];
    if (n.knob) {
        int pct = mapper.knob_value(n.channel, n.cc) * 100 / 127;
        if (pct < 0) pct = 0;
        if (pct > 127) pct = 127;
        std::snprintf(val, sizeof(val), "%3d%%", pct);
    } else {
        const bool lit = mapper.button_active() &&
                         mapper.active_ch() == n.channel &&
                         mapper.active_note() == n.note;
        std::snprintf(val, sizeof(val), "%3s", lit ? "\xe2\x97\x8f" : "\xe2\x97\x8b"); // ● / ○
    }
    if (focused) {
        std::printf("\033[1m\033[7m\033[36m[%-10.10s %s]\033[0m", n.label, val);
    } else {
        std::printf("\033[90m[%-10.10s %s]\033[0m", n.label, val);
    }
}
void draw_chip_slot(const xboxdj::NodeId* stack, int count, int row,
                    const xboxdj::Mapper& mapper) {
    if (row < count) {
        draw_chip(stack[row], mapper.focused() == stack[row], mapper);
    } else {
        std::printf("%*s", kChipWidth, "");
    }
}
void draw_group_header(const char* title) {
    const int len = static_cast<int>(std::strlen(title));
    const int pad = (kChipWidth - len) / 2;
    std::printf("\033[1m%*s\033[0m\033[1m%s\033[0m", pad > 0 ? pad : 0, "", title);
    const int trail = kChipWidth - pad - len;
    if (trail > 0) std::printf("%*s", trail, "");
}
// Crossfader bar with a center tick at value 64.
void draw_crossfader_bar(int value) {
    constexpr int kWidth = 32;
    constexpr int kCenter = kWidth / 2;
    int fill = (value * kWidth) / 127;
    if (fill < 0) fill = 0;
    if (fill > kWidth) fill = kWidth;
    std::printf("  \033[35mLT\033[0m ");
    for (int i = 0; i < kWidth; ++i) {
        if (i == fill) std::printf("\033[1m\033[35m|\033[0m");       // position marker
        else if (i == kCenter) std::printf("\033[90m|\033[0m");      // center tick
        else if (i < fill) std::printf("\033[36m\xe2\x96\x88\033[0m"); // █
        else std::printf("\033[90m\xe2\x96\x91\033[0m");              // ░
    }
    std::printf(" \033[35mRT\033[0m  \033[90mch2 CC8\033[0m %3d/127 %s\n", value,
                value == 64 ? "(center)" : (value < 64 ? "<- Deck 1" : "Deck 2 ->"));
}
// Focused-knob value bar with a marker at the R3 default.
void draw_value_bar(const xboxdj::Node& n, int value) {
    constexpr int kWidth = 32;
    const int fill = std::clamp((value * kWidth) / 127, 0, kWidth);
    const int def_mark = std::clamp((n.def * kWidth) / 127, 0, kWidth - 1);
    std::printf("  value ");
    for (int i = 0; i < kWidth; ++i) {
        if (i == fill) std::printf("\033[1m\033[36m|\033[0m");
        else if (i == def_mark) std::printf("\033[90m|\033[0m"); // R3 default tick
        else if (i < fill) std::printf("\033[36m\xe2\x96\x88\033[0m");
        else std::printf("\033[90m\xe2\x96\x91\033[0m");
    }
    std::printf("  \033[90mdefault %d\033[0m\n", n.def);
}
enum class FourDeckMode { Auto, ForceOn, ForceOff };

// Reads [Skin] show_4decks from ~/.mixxx/mixxx.cfg.
bool read_mixxx_show_4decks(const std::string& path) {
    bool show_4decks = false;
    FILE* f = std::fopen(path.c_str(), "r");
    if (f == nullptr) return false;
    char line[512];
    bool in_skin = false;
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') continue;
        if (*p == '[') {
            in_skin = (std::strncmp(p, "[Skin]", 6) == 0);
            continue;
        }
        if (in_skin && std::strncmp(p, "show_4decks", 11) == 0) {
            const char sep = p[11];
            if (sep == ' ' || sep == '\t' || sep == '=' || sep == '\0' || sep == '\n' || sep == '\r') {
                p += 11;
                while (*p == ' ' || *p == '\t' || *p == '=') ++p;
                show_4decks = (*p == '1');
            }
        }
    }
    std::fclose(f);
    return show_4decks;
}

static const char* dual_swap_badge(const xboxdj::Mapper& m) {
    switch (m.dual_swap_target()) {
    case xboxdj::DualSwapTarget::Vol: return "VOL SWAP";
    case xboxdj::DualSwapTarget::EqHigh: return "HI EQ SWAP";
    case xboxdj::DualSwapTarget::EqMid: return "MID EQ SWAP";
    case xboxdj::DualSwapTarget::EqLow: return "LO EQ SWAP";
    default: return nullptr;
    }
}
void draw_dashboard_4deck(const xboxdj::Mapper& mapper, const EventLog& log, bool gamepad_ok,
                          const char* gamepad_name, int subscriber_count, int client, int port) {
    std::printf("\033[2J\033[H"); // clear + home
    const int ad = mapper.active_deck();
    const char* ad_bg = ad == 1 ? "\033[46m\033[30m"
                      : ad == 3 ? "\033[44m\033[37m"
                      : ad == 2 ? "\033[43m\033[30m"
                      : ad == 4 ? "\033[103m\033[30m"
                                : "\033[45m\033[37m";
    std::printf("\033[1m\033[36mxbox-dj-midi\033[0m \033[90mSpatial Console v4.0 -> %s -> Mixxx\033[0m  "
                "\033[1m\033[45m\033[37m 1P 4-DECK \033[0m  "
                "\033[1m%s ACTIVE: D%d \033[0m  "
                "\033[90mL:D%d R:D%d\033[0m\n",
                xboxdj::MidiOut::kBackend, ad_bg, ad, mapper.left_deck(), mapper.right_deck());
    std::printf("%s: \033[32mXbox DJ MIDI\033[0m (%d:%d) subs:%d   Gamepad: %s%s%s\n",
                xboxdj::MidiOut::kBackend, client, port, subscriber_count,
                gamepad_ok ? "\033[32m" : "\033[33m", gamepad_name,
                gamepad_ok ? "\033[0m" : " (waiting...)");
    if (mapper.x_held()) {
        std::printf("\033[1m\033[33m[X HELD: LOOP SIZE UP/DN]\033[0m "
                    "\033[90mleft stick = loop double / halve\033[0m   ");
    } else {
        std::printf("%s \033[90mleft stick = move (always on)\033[0m   ",
                    mapper.nav_navigating() ? "\033[1m\033[32m[NAV: MOVING]\033[0m"
                                            : "\033[90m[NAV: READY]\033[0m");
    }
    if (mapper.button_active()) std::printf("\033[1m\033[33m[A]\033[0m ");
    if (mapper.b_held()) std::printf("\033[1m\033[36m[B:LOOP]\033[0m ");
    if (mapper.y_held()) std::printf("\033[1m\033[36m[Y:SYNC]\033[0m ");
    if (mapper.library_mode()) {
        char lib_badge[48];
        if (mapper.library_stage() == 1) std::snprintf(lib_badge, sizeof(lib_badge), " LIBRARY: SIDEBAR ");
        else if (mapper.library_stage() == 2) std::snprintf(lib_badge, sizeof(lib_badge), " LIBRARY: TRACKS ");
        else if (mapper.library_stage() == 3)
            std::snprintf(lib_badge, sizeof(lib_badge), " PICK DECK -> D%d ", mapper.library_target_deck());
        else std::snprintf(lib_badge, sizeof(lib_badge), " LIBRARY ");
        std::printf("\033[1m\033[45m\033[37m%s\033[0m ", lib_badge);
    }
    const char* dual_badge = dual_swap_badge(mapper);
    if (dual_badge != nullptr) {
        const int dl = mapper.dual_swap_left_deck() != 0 ? mapper.dual_swap_left_deck() : mapper.lb_deck();
        const int dr = mapper.dual_swap_right_deck() != 0 ? mapper.dual_swap_right_deck() : mapper.rb_deck();
        std::printf("\033[1m\033[43m\033[30m %s D%d<->D%d \033[0m ", dual_badge, dl, dr);
    } else if (mapper.override_deck() != 0) {
        const char* bname = (mapper.override_deck() == mapper.lb_deck()) ? "LB" : "RB";
        std::printf("\033[1m\033[46m\033[30m %s: DECK %d \033[0m ", bname, mapper.override_deck());
    }
    if (mapper.scratch_deck() != 0)
        std::printf("\033[1m\033[36m SCRATCH D%d \033[0m ", mapper.scratch_deck());
    if (!mapper.last_event().empty())
        std::printf("\033[90m[%s]\033[0m", mapper.last_event().c_str());
    std::printf("\n\n");

    // All 4 deck volumes in console order: D3 | D1 | D2 | D4.
    auto deck_fmt = [&mapper](int d, const char* col) {
        const char* mark = (mapper.active_deck() == d) ? "*" : " ";
        std::printf("  %s%sD%d=%3d%%\033[0m", col, mark, d,
                    mapper.knob_value(xboxdj::deck_to_channel(d), 7) * 100 / 127);
    };
    std::printf("\033[1mVolumes:\033[0m");
    deck_fmt(3, "\033[34m");
    deck_fmt(1, "\033[36m");
    deck_fmt(2, "\033[33m");
    deck_fmt(4, "\033[93m");
    std::printf("   \033[90m(L: LB=D%d  R: RB=D%d)\033[0m\n", mapper.lb_deck(), mapper.rb_deck());

    // Focused control detail bar.
    {
        const xboxdj::Node& f = mapper.focused_node();
        const int ch = mapper.focused_channel();
        std::printf("\n\033[1mFocus:\033[0m \033[1m%s\033[0m \033[90m(%s)\033[0m  ",
                    mapper.focused_label().c_str(), mapper.focused_id_str().c_str());
        if (f.knob) {
            const int val = mapper.knob_value(ch, f.cc);
            std::printf("\033[36m[KNOB]\033[0m ch%d CC%d  latched %3d/127  \033[90mR3 resets\033[0m\n",
                        ch, f.cc, val);
            draw_value_bar(f, val);
        } else {
            std::printf("\033[35m[BTN]\033[0m  ch%d note %d  \033[90mA = hold %s\033[0m\n",
                        ch, f.note, mapper.focused_label().c_str());
        }
    }
    draw_crossfader_bar(mapper.knob_value(2, 8));
    std::printf("\n\033[1mLast MIDI events:\033[0m\n");
    if (log.lines.empty()) {
        std::printf("  (none yet)\n");
    } else {
        for (const auto& l : log.lines) std::printf("  %s\n", l.c_str());
    }
    std::printf("\n\033[1m4-DECK COMBOS\033[0m\n");
    std::printf("\033[90m  LB: Go/Flip Left (D1<->D3)   RB: Go/Flip Right (D2<->D4)"
                "   LT/RT=Xfade   q=quit\033[0m\n");
    std::printf("\033[90m  Swap: LB+RStick(D3<->D1)  RB+LStick(D2<->D4)"
                "  LB+RB+RStick(D1<->D2/D3<->D4) +LStick(D3<->D2/D1<->D4)\033[0m\n");
    std::printf("\033[90m  Loop: B   Size: X+LStick   DropCut: X+B/X+A"
                "   Scratch: LB+LStick / RB+RStick   Reset: LB+RB+R3\033[0m\n");
    std::printf("\033[90m  JUMPS: M1 Vol  M2 Play  L3 HC1  Back Filter"
                "   Start: 4-Deck Lib (Stick/LB/RB + A Load + B Back)\033[0m\n");
    std::fflush(stdout);
}
void draw_dashboard(const xboxdj::Mapper& mapper, const EventLog& log, bool gamepad_ok,
                    const char* gamepad_name, int subscriber_count, int client, int port) {
    if (mapper.is_1p_4deck()) {
        draw_dashboard_4deck(mapper, log, gamepad_ok, gamepad_name, subscriber_count, client, port);
        return;
    }
    std::printf("\033[2J\033[H"); // clear + home
    // Title + active-deck badge.
    std::printf("\033[1m\033[36mxbox-dj-midi\033[0m \033[90mSpatial Console v3.9 -> %s -> Mixxx\033[0m  ", xboxdj::MidiOut::kBackend);
    if (mapper.active_deck() == 1)
        std::printf("\033[1m\033[42m\033[30m ACTIVE DECK: D1 \033[0m");
    else
        std::printf("\033[1m\033[45m\033[37m ACTIVE DECK: D2 \033[0m");
    std::printf("\n");
    const std::string subs_text = xboxdj::MidiOut::kKnowsSubscribers
        ? "(" + std::to_string(client) + ":" + std::to_string(port) + ") subs:" +
              std::to_string(subscriber_count)
        : "(virtual source)";
    std::printf("%s: \033[32mXbox DJ MIDI\033[0m %s   Gamepad: %s%s%s\n",
                xboxdj::MidiOut::kBackend, subs_text.c_str(),
                gamepad_ok ? "\033[32m" : "\033[33m", gamepad_name,
                gamepad_ok ? "\033[0m" : " (waiting...)");
    // Navigation badge (left stick is always on) + B/Y/X hold indicators.
    // While X is held the left stick switches to loop sizing, not navigation.
    if (mapper.x_held()) {
        std::printf("\033[1m\033[33m[X HELD: LOOP SIZE UP/DN]\033[0m "
                    "\033[90mleft stick = loop double / halve\033[0m   ");
    } else {
        std::printf("%s \033[90mleft stick = move (always on)\033[0m   ",
                    mapper.nav_navigating() ? "\033[1m\033[32m[NAV: MOVING]\033[0m"
                                            : "\033[90m[NAV: READY]\033[0m");
    }
    if (mapper.button_active()) std::printf("\033[1m\033[33m[A]\033[0m ");
    if (mapper.b_held()) std::printf("\033[1m\033[36m[B:LOOP]\033[0m ");
    if (mapper.y_held()) std::printf("\033[1m\033[36m[Y:SYNC]\033[0m ");
    if (mapper.library_mode()) {
        const char* badge = " LIBRARY ";
        if (mapper.library_stage() == 1) badge = " LIBRARY: SIDEBAR ";
        else if (mapper.library_stage() == 2) badge = " LIBRARY: TRACKS ";
        else if (mapper.library_stage() == 3)
            badge = mapper.library_target_deck() == 2 ? " PICK DECK -> D2 " : " PICK DECK -> D1 ";
        std::printf("\033[1m\033[45m\033[37m%s\033[0m ", badge);
    }
    if (mapper.override_deck() == 1) std::printf("\033[1m\033[46m\033[30m LB: DECK 1 \033[0m ");
    else if (mapper.override_deck() == 2) std::printf("\033[1m\033[43m\033[30m RB: DECK 2 \033[0m ");
    if (const char* badge = dual_swap_badge(mapper))
        std::printf("\033[1m\033[43m\033[30m %s \033[0m ", badge);
    if (mapper.scratch_deck() == 1) std::printf("\033[1m\033[36m SCRATCH D1 \033[0m ");
    if (mapper.scratch_deck() == 2) std::printf("\033[1m\033[33m SCRATCH D2 \033[0m ");
    std::printf("\n\n");
    // Column headers.
    std::printf("  ");
    draw_group_header("DECK 1");
    std::printf("\033[90m |\033[0m ");
    draw_group_header("D1 EQ/STRIP/D2 EQ");
    std::printf("\033[90m |\033[0m ");
    draw_group_header("MASTER");
    std::printf("\033[90m |\033[0m ");
    draw_group_header("DECK 2");
    std::printf("\n");
    // 15 node rows: DECK 1 | middle (EQ + strips + xfade) | MASTER | DECK 2.
    for (int row = 0; row < kStackRows; ++row) {
        std::printf("  ");
        draw_chip_slot(kDeck1Stack, 13, row, mapper);
        std::printf("\033[90m |\033[0m ");
        draw_chip_slot(kMiddleStack, kStackRows, row, mapper);
        std::printf("\033[90m |\033[0m ");
        draw_chip_slot(kMasterStack, 4, row, mapper);
        std::printf("\033[90m |\033[0m ");
        draw_chip_slot(kDeck2Stack, 13, row, mapper);
        std::printf("\n");
    }
    // Focused control detail bar.
    {
        const xboxdj::Node& f = mapper.focused_node();
        std::printf("\n\033[1mFocus:\033[0m \033[1m%s\033[0m  ", f.label);
        if (f.knob) {
            std::printf("\033[36m[KNOB]\033[0m ch%d CC%d  latched %3d/127  \033[90mR3 resets\033[0m\n",
                        f.channel, f.cc, mapper.knob_value(f.channel, f.cc));
            draw_value_bar(f, mapper.knob_value(f.channel, f.cc));
        } else {
            std::printf("\033[35m[BTN]\033[0m  ch%d note %d  \033[90mA = hold %s\033[0m\n",
                        f.channel, f.note, f.label);
        }
    }
    draw_crossfader_bar(mapper.knob_value(2, 8));
    std::printf("\n\033[1mLast MIDI events:\033[0m\n");
    if (log.lines.empty()) {
        std::printf("  (none yet)\n");
    } else {
        for (const auto& l : log.lines) std::printf("  %s\n", l.c_str());
    }
    std::printf("\n\033[1mCOMBOS CHEAT SHEET\033[0m\n");
    std::printf("\033[90m  Cue->Play: Hold A(Cue)+B/M2"
                "    DropCut: X+B(Play)/X+A(HC1)"
                "    Vol/EQ Swap: LB+RB+RStick\033[0m\n");
    std::printf("\033[90m  Loop: B    Size: Hold X+LStick"
                "    Reset(no Gain/Rate, SyncOff): LB+RB+R3"
                "    LT/RT=Xfade    q=quit\033[0m\n");
    std::printf("\033[90m  JUMPS: M1 Vol  M2 Play  L3 HC1  Back Filter"
                "  Start: Lib (Stick + A Enter/Load + B Back)  LB/RB tap Mirror\033[0m\n");
    std::printf("\033[90m  HC1-8: A=Hit R3=Clr"
                "    Scratch: Hold LB/RB + Spin Stick (CCW Fwd / CW Rew)"
                "    Off-Deck: Hold LB/RB + A/B/Y/M1/M2\033[0m\n");
    std::fflush(stdout);
}
void draw_dashboard_2p(const xboxdj::Mapper& p1, const xboxdj::Mapper& p2,
                       const EventLog& log,
                       bool p1_ok, const char* p1_name,
                       bool p2_ok, const char* p2_name,
                       int subscriber_count, int client, int port) {
    std::printf("\033[2J\033[H");
    std::printf("\033[1m\033[36mxbox-dj-midi\033[0m \033[90mSpatial Console v3.9 -> %s -> Mixxx\033[0m  "
                "\033[1m\033[44m\033[37m 2-PLAYER B2B (4-DECK) \033[0m\n", xboxdj::MidiOut::kBackend);
    std::printf("%s: \033[32mXbox DJ MIDI\033[0m (%d:%d) subs:%d\n\n", xboxdj::MidiOut::kBackend, client, port, subscriber_count);

    auto draw_player = [](const char* tag, const char* color, const xboxdj::Mapper& m,
                          bool ok, const char* name, const char* lb_lbl, const char* rb_lbl) {
        const xboxdj::Node& f = m.focused_node();
        const int ch = m.focused_channel();
        std::printf("%s\033[1m%s\033[0m  Active: \033[1mD%d\033[0m  (%s / %s)   Pad: %s%s\033[0m\n",
                    color, tag, m.active_deck(), lb_lbl, rb_lbl,
                    ok ? "\033[32m" : "\033[33m", ok ? name : "disconnected");
        std::printf("  Focus: \033[1m%-14s\033[0m (%s)", m.focused_label().c_str(), m.focused_id_str().c_str());
        if (f.knob) {
            std::printf("  [KNOB ch%d CC%d = %3d/127]", ch, f.cc, m.knob_value(ch, f.cc));
        } else {
            std::printf("  [BTN ch%d note %d]", ch, f.note);
        }
        if (m.library_mode()) std::printf("  \033[1m\033[45m\033[37m LIB S%d->D%d \033[0m", m.library_stage(), m.library_target_deck());
        if (const char* badge = dual_swap_badge(m))
            std::printf("  \033[1m\033[43m\033[30m %s \033[0m", badge);
        if (m.scratch_deck() != 0) std::printf("  \033[1m\033[36m SCRATCH D%d \033[0m", m.scratch_deck());
        else if (m.override_deck() != 0) std::printf("  \033[1m\033[43m\033[30m OVR D%d \033[0m", m.override_deck());
        if (!m.last_event().empty()) std::printf("  \033[90m[%s]\033[0m", m.last_event().c_str());
        std::printf("\n");
        const int ld = m.lb_deck(), rd = m.rb_deck();
        std::printf("  Volumes: D%d=%3d%%  D%d=%3d%%\n\n",
                    ld, m.knob_value(xboxdj::deck_to_channel(ld), 7) * 100 / 127,
                    rd, m.knob_value(xboxdj::deck_to_channel(rd), 7) * 100 / 127);
    };

    draw_player("P1 [LEFT SIDE] ", "\033[36m", p1, p1_ok, p1_name, "LB=D3", "RB=D1");
    draw_player("P2 [RIGHT SIDE]", "\033[33m", p2, p2_ok, p2_name, "LB=D2", "RB=D4");

    draw_crossfader_bar(p1.knob_value(2, 8));
    std::printf("\n\033[1mLast MIDI events:\033[0m\n");
    if (log.lines.empty()) {
        std::printf("  (none yet)\n");
    } else {
        for (const auto& l : log.lines) std::printf("  %s\n", l.c_str());
    }
    std::printf("\n\033[1m2P B2B CONTROLS\033[0m\n");
    std::printf("\033[90m  P1 Left: LB=D3  RB=D1   |   P2 Right: LB=D2  RB=D4   |   Unplug 2nd dongle -> auto 1P\033[0m\n");
    std::printf("\033[90m  Vol/EQ Swap: LB+RB+RStick (same side)   DropCut: X+B/X+A (same side)   Start: Shared Lib   q=quit\033[0m\n");
    std::fflush(stdout);
}

// ---------------------------------------------------------------------------
// Monitor / verbose loop
// ---------------------------------------------------------------------------
int run_monitor(xboxdj::MidiOut& midi, bool verbose,
                 const std::string& sim_host, int sim_port, bool force_2p,
                 FourDeckMode four_deck_mode) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    const char* home = std::getenv("HOME");
    const std::string cfg_path = std::string(home ? home : ".") + "/.config/xbox-dj-midi/config.json";
    const xboxdj::MapperConfig cfg = xboxdj::load_config(cfg_path);
#ifdef __APPLE__
    // The official macOS build of Mixxx is sandboxed.
    const char* mixxx_cfg_rel = "/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxx.cfg";
#else
    const char* mixxx_cfg_rel = "/.mixxx/mixxx.cfg";
#endif
    const std::string mixxx_cfg_path = std::string(home ? home : ".") + mixxx_cfg_rel;
    struct stat mixxx_cfg_st{};
    bool mixxx_cfg_st_valid = false;
    bool live_mixxx_4deck_seen = false;
    bool initial_4deck = false;
    if (four_deck_mode == FourDeckMode::ForceOn) {
        initial_4deck = true;
    } else if (four_deck_mode == FourDeckMode::Auto) {
        if (::stat(mixxx_cfg_path.c_str(), &mixxx_cfg_st) == 0) {
            mixxx_cfg_st_valid = true;
            initial_4deck = read_mixxx_show_4decks(mixxx_cfg_path);
        }
    }

    struct GamepadSlot {
        SDL_Gamepad* gp = nullptr;
        SDL_JoystickID id = 0;
        xboxdj::Mapper mapper;
        explicit GamepadSlot(const xboxdj::MapperConfig& c, xboxdj::PlayerSide s, bool four_deck = false)
            : mapper(c, s, four_deck) {}
    };
    GamepadSlot slots[2] = {
        GamepadSlot{cfg, force_2p ? xboxdj::PlayerSide::Left : xboxdj::PlayerSide::Single, initial_4deck},
        GamepadSlot{cfg, xboxdj::PlayerSide::Right, false},
    };
    bool two_player = force_2p;
    double shared_xfade_val = 64.0;
    int shared_xfade_sent = 64;
    EventLog log;

    auto emit_events = [&](const std::vector<xboxdj::MidiEvent>& events, const char* prefix = nullptr) {
        for (const auto& ev : events) {
            switch (ev.type) {
            case xboxdj::MidiEvent::Type::NoteOn:
                midi.send_note_on(ev.channel, ev.data1, ev.data2);
                break;
            case xboxdj::MidiEvent::Type::NoteOff:
                midi.send_note_off(ev.channel, ev.data1, ev.data2);
                break;
            case xboxdj::MidiEvent::Type::ControlChange:
                midi.send_cc(ev.channel, ev.data1, ev.data2);
                break;
            }
            const std::string desc = prefix ? (std::string(prefix) + ev.describe()) : ev.describe();
            log.push(desc);
            if (verbose) {
                std::printf("%s\n", desc.c_str());
                std::fflush(stdout);
            }
        }
    };

    auto enter_2p = [&]() {
        if (two_player) return;
        two_player = true;
        emit_events(slots[0].mapper.release_all_holds(), "[P1] ");
        emit_events(slots[1].mapper.release_all_holds(), "[P2] ");
        slots[0].mapper.set_side(xboxdj::PlayerSide::Left);
        slots[1].mapper.set_side(xboxdj::PlayerSide::Right);
        // Center shared crossfader on entering 2P B2B mode so players mix via volume levers.
        shared_xfade_val = 64.0;
        shared_xfade_sent = 64;
        slots[0].mapper.sync_crossfader(shared_xfade_val, shared_xfade_sent);
        slots[1].mapper.sync_crossfader(shared_xfade_val, shared_xfade_sent);
        midi.send_cc(2, 8, 64);
        log.push("MODE: 2P B2B (P1: D3/D1 | P2: D2/D4) — XFADE CENTERED");
    };

    auto exit_2p = [&](const char* reason) {
        if (!two_player || force_2p) return;
        two_player = false;
        emit_events(slots[0].mapper.release_all_holds(), "[P1] ");
        emit_events(slots[1].mapper.release_all_holds(), "[P2] ");
        slots[0].mapper.set_side(xboxdj::PlayerSide::Single);
        slots[0].mapper.sync_crossfader(shared_xfade_val, shared_xfade_sent);
        log.push(reason);
    };

    auto adopt_gamepads = [&]() {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (ids != nullptr) {
            for (int i = 0; i < count; ++i) {
                const SDL_JoystickID cand = ids[i];
                if ((slots[0].gp != nullptr && slots[0].id == cand) ||
                    (slots[1].gp != nullptr && slots[1].id == cand)) {
                    continue;
                }
                if (slots[0].gp == nullptr) {
                    slots[0].gp = SDL_OpenGamepad(cand);
                    if (slots[0].gp != nullptr) slots[0].id = cand;
                } else if (slots[1].gp == nullptr) {
                    slots[1].gp = SDL_OpenGamepad(cand);
                    if (slots[1].gp != nullptr) slots[1].id = cand;
                }
            }
            SDL_free(ids);
        }
        if (slots[0].gp != nullptr && slots[1].gp != nullptr) {
            enter_2p();
        }
    };
    adopt_gamepads();
    if (force_2p) {
        midi.send_cc(2, 8, 64);
        log.push("MODE: 2P B2B (--2p forced)");
    } else if (four_deck_mode == FourDeckMode::ForceOn) {
        log.push("MODE: 1P 4-DECK (--4deck forced)");
    } else if (four_deck_mode == FourDeckMode::ForceOff) {
        log.push("MODE: 1P 2-DECK (--2deck forced)");
    } else if (initial_4deck) {
        log.push("MODE: 1P 4-DECK (mixxx.cfg show_4decks=1)");
    }

    Uint64 last_draw = 0;
    Uint64 last_sub_check = 0;
    Uint64 last_cfg_check = SDL_GetTicks();
    Uint64 last_tick = SDL_GetTicks();
    int subs = 0;
    xboxdj::HudTx hud; // UDP state broadcast for xbox-dj-hud (no-op if unused)
    SimUdp sim;
    SimUdp* sim_ptr = nullptr;
    if (sim_port > 0) {
        std::string err;
        if (!sim.open(sim_host, sim_port, err)) {
            std::fprintf(stderr, "sim udp disabled: %s\n", err.c_str());
        } else {
            std::fprintf(stderr, "sim udp listening on %s:%d\n", sim_host.c_str(), sim_port);
            sim_ptr = &sim;
        }
    }
    auto flash_of = [](const xboxdj::Mapper& m) -> const char* {
        return m.button_active() ? "A"
             : m.b_held() ? "B"
             : m.x_held() ? "X"
             : m.y_held() ? "Y" : "";
    };

    while (!g_stop.load()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT:
                g_stop.store(true);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.key == SDLK_Q) g_stop.store(true);
                break;
            case SDL_EVENT_GAMEPAD_ADDED:
                adopt_gamepads();
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (slots[1].gp != nullptr && e.gdevice.which == slots[1].id) {
                    SDL_CloseGamepad(slots[1].gp);
                    slots[1].gp = nullptr;
                    slots[1].id = 0;
                    emit_events(slots[1].mapper.release_all_holds(), "[P2] ");
                    exit_2p("MODE: 1P (P2 disconnected)");
                } else if (slots[0].gp != nullptr && e.gdevice.which == slots[0].id) {
                    SDL_CloseGamepad(slots[0].gp);
                    slots[0].gp = nullptr;
                    slots[0].id = 0;
                    emit_events(slots[0].mapper.release_all_holds(), "[P1] ");
                    if (slots[1].gp != nullptr && !force_2p) {
                        // Promote remaining controller to Slot 0 in 1P mode.
                        emit_events(slots[1].mapper.release_all_holds(), "[P2] ");
                        slots[0].gp = slots[1].gp;
                        slots[0].id = slots[1].id;
                        slots[1].gp = nullptr;
                        slots[1].id = 0;
                        exit_2p("MODE: 1P (P1 disconnected, P2 promoted)");
                    }
                }
                break;
            default:
                break;
            }
        }
        if (sim_ptr != nullptr) sim_ptr->drain();
        {
            bool fb_4d = false;
            if (midi.poll_four_deck_feedback(fb_4d) && four_deck_mode == FourDeckMode::Auto) {
                live_mixxx_4deck_seen = true;
                if (slots[0].mapper.four_deck() != fb_4d) {
                    if (!two_player) emit_events(slots[0].mapper.release_all_holds());
                    slots[0].mapper.set_four_deck(fb_4d);
                    const char* msg = fb_4d ? "MODE: 1P 4-DECK (Mixxx live)"
                                            : "MODE: 1P 2-DECK (Mixxx live)";
                    log.push(msg);
                    if (verbose) {
                        std::printf("%s\n", msg);
                        std::fflush(stdout);
                    }
                }
            }
        }
        // Real elapsed frame time for nav repeat + knob rate (~16-20 ms).
        const Uint64 now = SDL_GetTicks();
        int dt = static_cast<int>(now - last_tick);
        last_tick = now;
        if (dt > 100) dt = 100; // clamp hitches (window unfocused, etc.)

        if (!two_player) {
            xboxdj::GamepadInput in;
            if (slots[0].gp != nullptr) read_gamepad(slots[0].gp, in);
            else if (sim_ptr != nullptr && sim_ptr->live()) in = sim_ptr->in;
            const auto events = slots[0].mapper.update(in, dt);
            shared_xfade_val = slots[0].mapper.crossfader_value();
            shared_xfade_sent = slots[0].mapper.crossfader_sent();
            emit_events(events);
        } else {
            xboxdj::GamepadInput in1, in2;
            if (slots[0].gp != nullptr) read_gamepad(slots[0].gp, in1);
            else if (sim_ptr != nullptr && sim_ptr->live()) in1 = sim_ptr->in;
            if (slots[1].gp != nullptr) read_gamepad(slots[1].gp, in2);

            // P1 update (library blocked if P2 owns it)
            const bool p2_has_lib = slots[1].mapper.library_mode();
            slots[0].mapper.sync_crossfader(shared_xfade_val, shared_xfade_sent);
            const auto ev1 = slots[0].mapper.update(in1, dt, p2_has_lib);
            if (slots[0].mapper.crossfader_value() != shared_xfade_val ||
                slots[0].mapper.crossfader_sent() != shared_xfade_sent) {
                shared_xfade_val = slots[0].mapper.crossfader_value();
                shared_xfade_sent = slots[0].mapper.crossfader_sent();
            }

            // P2 update (library blocked if P1 owns it, including same-frame Start)
            const bool p1_has_lib = slots[0].mapper.library_mode();
            slots[1].mapper.sync_crossfader(shared_xfade_val, shared_xfade_sent);
            const auto ev2 = slots[1].mapper.update(in2, dt, p1_has_lib);
            if (slots[1].mapper.crossfader_value() != shared_xfade_val ||
                slots[1].mapper.crossfader_sent() != shared_xfade_sent) {
                shared_xfade_val = slots[1].mapper.crossfader_value();
                shared_xfade_sent = slots[1].mapper.crossfader_sent();
                slots[0].mapper.sync_crossfader(shared_xfade_val, shared_xfade_sent);
            }

            emit_events(ev1, "[P1] ");
            emit_events(ev2, "[P2] ");
        }

        if (now - last_sub_check >= 1000) { // subscriber poll is an ioctl; keep it cheap
            last_sub_check = now;
            subs = midi.subscriber_count();
        }
        if (four_deck_mode == FourDeckMode::Auto && !live_mixxx_4deck_seen && now - last_cfg_check >= 1000) {
            last_cfg_check = now;
            struct stat st{};
            bool next_4d = false;
            if (::stat(mixxx_cfg_path.c_str(), &st) != 0) {
                if (mixxx_cfg_st_valid) {
                    mixxx_cfg_st_valid = false;
                    next_4d = false;
                } else {
                    next_4d = slots[0].mapper.four_deck();
                }
            } else {
                const bool changed = !mixxx_cfg_st_valid ||
                                     st.st_mtime != mixxx_cfg_st.st_mtime ||
                                     XBOXDJ_MTIME_NSEC(st) != XBOXDJ_MTIME_NSEC(mixxx_cfg_st);
                if (changed) {
                    mixxx_cfg_st = st;
                    mixxx_cfg_st_valid = true;
                    next_4d = read_mixxx_show_4decks(mixxx_cfg_path);
                } else {
                    next_4d = slots[0].mapper.four_deck();
                }
            }
            if (next_4d != slots[0].mapper.four_deck()) {
                if (!two_player) emit_events(slots[0].mapper.release_all_holds());
                slots[0].mapper.set_four_deck(next_4d);
                log.push(next_4d ? "MODE: 1P 4-DECK (mixxx.cfg show_4decks=1)"
                                 : "MODE: 1P 2-DECK (mixxx.cfg show_4decks=0)");
            }
        }
        const bool sim_live = sim_ptr != nullptr && sim_ptr->live();
        const bool p1_ok = slots[0].gp != nullptr || sim_live;
        const bool p2_ok = slots[1].gp != nullptr;
        if (!two_player) {
            hud.tick(slots[0].mapper, p1_ok, flash_of(slots[0].mapper), now);
        } else {
            hud.tick_2p(slots[0].mapper, p1_ok, flash_of(slots[0].mapper),
                        slots[1].mapper, p2_ok, flash_of(slots[1].mapper), now);
        }
        if (!verbose && now - last_draw >= 50) { // ~20 fps dashboard
            last_draw = now;
            const char* name1 = slots[0].gp != nullptr ? SDL_GetGamepadName(slots[0].gp)
                                : sim_live ? "EasySMX X15 sim"
                                : "none";
            if (!two_player) {
                draw_dashboard(slots[0].mapper, log, p1_ok, name1, subs,
                               midi.client_id(), midi.port_id());
            } else {
                const char* name2 = slots[1].gp != nullptr ? SDL_GetGamepadName(slots[1].gp) : "none";
                draw_dashboard_2p(slots[0].mapper, slots[1].mapper, log,
                                  p1_ok, name1, p2_ok, name2, subs,
                                  midi.client_id(), midi.port_id());
            }
        }
        SDL_Delay(15); // ~60 fps polling -> real dt ~16-20 ms
    }
    sim.close();
    emit_events(slots[0].mapper.release_all_holds());
    emit_events(slots[1].mapper.release_all_holds());
    if (slots[0].gp != nullptr) SDL_CloseGamepad(slots[0].gp);
    if (slots[1].gp != nullptr) SDL_CloseGamepad(slots[1].gp);
    SDL_Quit();
    return 0;
}
// ---------------------------------------------------------------------------
// --check-device
// ---------------------------------------------------------------------------
int run_check_device() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    const bool sdl_ok = SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS);
    const auto report = xboxdj::probe_devices(sdl_ok);
    std::printf("%s", xboxdj::format_probe_report(report).c_str());
    std::printf("\n%s MIDI ports:\n", xboxdj::MidiOut::kBackend);
    const auto ports = xboxdj::MidiOut::list_ports();
    bool found = false;
    for (const auto& p : ports) {
        std::printf("  %d:%d '%s'%s\n", p.client, p.port, p.name.c_str(),
                    p.readable ? " [readable]" : "");
        if (p.name == "Xbox DJ MIDI" && p.readable) {
            found = true;
            if (xboxdj::MidiOut::kKnowsSubscribers)
                std::printf("    -> subscribers: %d\n", xboxdj::MidiOut::count_subscribers(p.client, p.port));
        }
    }
    if (!found) std::printf("  (no 'Xbox DJ MIDI' port — is the translator running?)\n");
    if (sdl_ok) SDL_Quit();
    return 0; // diagnostic: always exit 0
}
// ---------------------------------------------------------------------------
void print_usage() {
    std::printf(
        "usage: xbox-dj-midi [options]\n"
        "  --monitor              live Spatial Console v4.0 (auto 1P 2D/4D & 2P B2B, default)\n"
        "  --4deck                force 1-Player 4-Deck mode (ignore mixxx.cfg show_4decks)\n"
        "  --2deck                force 1-Player 2-Deck mode (ignore mixxx.cfg show_4decks)\n"
        "  --2p                   force 2-Player B2B mode even with <2 controllers\n"
        "  --sim-udp [HOST:PORT]  read EasySMX X15 telemetry (default 127.0.0.1:45822)\n"
        "  --verbose              plain-text MIDI event stream\n"
        "  --check-device         non-blocking device diagnostic (exit 0)\n"
        "  --self-test            deterministic synthetic input -> real ALSA port\n"
        "    --delay-ms N         inter-event delay during --self-test (default 0)\n"
        "    --wait-subscriber-ms N  wait for a Mixxx subscriber (default 0)\n"
        "  -h, --help             this text\n");
}
} // namespace
int main(int argc, char** argv) {
    install_signal_handlers();
    enum class Mode { Monitor, Verbose, CheckDevice, SelfTest };
    Mode mode = Mode::Monitor;
    int delay_ms = 0;
    int wait_sub_ms = 0;
    bool sim_udp = false;
    bool force_2p = false;
    FourDeckMode four_deck_mode = FourDeckMode::Auto;
    std::string sim_host = "127.0.0.1";
    int sim_port = 45822;
    for (int i = 1; i < argc; ++i) {
        const std::string arg{argv[i]};
        if (arg == "--monitor") mode = Mode::Monitor;
        else if (arg == "--4deck") four_deck_mode = FourDeckMode::ForceOn;
        else if (arg == "--2deck") four_deck_mode = FourDeckMode::ForceOff;
        else if (arg == "--2p" || arg == "--multiplayer") force_2p = true;
        else if (arg == "--sim-udp") {
            sim_udp = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                const std::string spec{argv[++i]};
                const auto colon = spec.rfind(':');
                if (colon == std::string::npos) {
                    sim_port = std::atoi(spec.c_str());
                } else {
                    sim_host = spec.substr(0, colon);
                    if (sim_host == "localhost") sim_host = "127.0.0.1";
                    sim_port = std::atoi(spec.c_str() + colon + 1);
                }
                if (sim_port <= 0 || sim_port > 65535) {
                    std::fprintf(stderr, "bad --sim-udp port in '%s'\n", spec.c_str());
                    return 2;
                }
            }
        }
        else if (arg == "--verbose") mode = Mode::Verbose;
        else if (arg == "--check-device") mode = Mode::CheckDevice;
        else if (arg == "--self-test") mode = Mode::SelfTest;
        else if (arg == "--delay-ms" && i + 1 < argc) delay_ms = std::atoi(argv[++i]);
        else if (arg == "--wait-subscriber-ms" && i + 1 < argc) wait_sub_ms = std::atoi(argv[++i]);
        else if (arg == "-h" || arg == "--help") { print_usage(); return 0; }
        else { std::fprintf(stderr, "unknown argument: %s\n", arg.c_str()); print_usage(); return 2; }
    }
    switch (mode) {
    case Mode::CheckDevice:
        return run_check_device();
    case Mode::SelfTest:
        return run_self_test(delay_ms, wait_sub_ms);
    case Mode::Monitor:
    case Mode::Verbose: {
        xboxdj::MidiOut midi;
        std::string err;
        if (!midi.open(err)) {
            std::fprintf(stderr, "Failed to open %s MIDI port 'Xbox DJ MIDI': %s\n",
                         xboxdj::MidiOut::kBackend, err.c_str());
            return 1;
        }
        std::fprintf(stderr, "%s port ready: Xbox DJ MIDI\n", xboxdj::MidiOut::kBackend);
        const int rc = run_monitor(midi, mode == Mode::Verbose,
                                   sim_udp ? sim_host : std::string(),
                                   sim_udp ? sim_port : 0, force_2p, four_deck_mode);
        midi.close();
        return rc;
    }
    }
    return 0;
}