// xbox-dj-midi: SDL3 Xbox DJ controller -> ALSA Sequencer MIDI translator for Mixxx.
// Spatial Console v3.3: 37-node LateNight graph HUD, always-on left-stick nav,
// right-stick knobs, B/Y/X deck actions, LB/RB tap mirror jumps, LB+RB+R3
// ultimate deck reset, UDP state broadcast for the xbox-dj-hud Wayland overlay.
#include "mapper.hpp"
#include "midi_out.hpp"
#include "usb_probe.hpp"
#include "hud_tx.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

// Spatial-console self-test (src/self_test.cpp): deterministic synthetic input
// covering every v3.3 rule and all 37 graph nodes, emitted on the real ALSA port.
int run_self_test(int delay_ms, int wait_subscriber_ms);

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
    in.a = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_SOUTH);
    in.b = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_EAST);
    in.x = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_WEST);
    in.y = SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_NORTH);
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
// ---------------------------------------------------------------------------
// Dashboard (Spatial Console v3.3: 37-node LateNight graph)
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
    xboxdj::D1_START, xboxdj::D1_CUE, xboxdj::D1_PLAY, xboxdj::D1_HC1, xboxdj::D1_HC2,
    xboxdj::D1_HC3, xboxdj::D1_HC4, xboxdj::D1_SYNC, xboxdj::D1_RATE};
constexpr xboxdj::NodeId kMiddleStack[] = {
    xboxdj::D1_EQ_HIGH, xboxdj::D1_EQ_MID, xboxdj::D1_EQ_LOW, xboxdj::D1_FILTER,
    xboxdj::D1_GAIN, xboxdj::D1_PFL, xboxdj::D1_VOL, xboxdj::CROSSFADER,
    xboxdj::D2_PFL, xboxdj::D2_GAIN, xboxdj::D2_VOL, xboxdj::D2_EQ_HIGH,
    xboxdj::D2_EQ_MID, xboxdj::D2_EQ_LOW, xboxdj::D2_FILTER};
constexpr xboxdj::NodeId kMasterStack[] = {
    xboxdj::MASTER_MAIN, xboxdj::MASTER_BAL, xboxdj::MASTER_HEAD, xboxdj::MASTER_HMIX};
constexpr xboxdj::NodeId kDeck2Stack[] = {
    xboxdj::D2_START, xboxdj::D2_CUE, xboxdj::D2_PLAY, xboxdj::D2_HC1, xboxdj::D2_HC2,
    xboxdj::D2_HC3, xboxdj::D2_HC4, xboxdj::D2_SYNC, xboxdj::D2_RATE};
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
void draw_dashboard(const xboxdj::Mapper& mapper, const EventLog& log, bool gamepad_ok,
                    const char* gamepad_name, int subscriber_count, int client, int port) {
    std::printf("\033[2J\033[H"); // clear + home
    // Title + active-deck badge.
    std::printf("\033[1m\033[36mxbox-dj-midi\033[0m \033[90mSpatial Console v3.3 -> ALSA -> Mixxx\033[0m  ");
    if (mapper.active_deck() == 1)
        std::printf("\033[1m\033[42m\033[30m ACTIVE DECK: D1 \033[0m");
    else
        std::printf("\033[1m\033[45m\033[37m ACTIVE DECK: D2 \033[0m");
    std::printf("\n");
    std::printf("ALSA: \033[32mXbox DJ MIDI\033[0m (%d:%d) subs:%d   Gamepad: %s%s%s\n",
                client, port, subscriber_count,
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
        draw_chip_slot(kDeck1Stack, 9, row, mapper);
        std::printf("\033[90m |\033[0m ");
        draw_chip_slot(kMiddleStack, kStackRows, row, mapper);
        std::printf("\033[90m |\033[0m ");
        draw_chip_slot(kMasterStack, 4, row, mapper);
        std::printf("\033[90m |\033[0m ");
        draw_chip_slot(kDeck2Stack, 9, row, mapper);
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
    std::printf("\n\033[90mLStick=Move  RStick=Turn  A=Press  B=Loop  X+LStick=LoopSz  "
                "X=Load(tap)  Y=Sync+Jump  M1/Left=Vol  M2/Right=Play  L3=HC1  "
                "Back=Filter  Start=Xfade  LB/RB=Mirror  LT/RT=Xfade  R3=Reset/ClrHC  "
                "LB+RB+R3=DeckReset  DPadUp/Dn=Lib  q=quit\033[0m\n");
    std::fflush(stdout);
}
// ---------------------------------------------------------------------------
// Monitor / verbose loop
// ---------------------------------------------------------------------------
int run_monitor(xboxdj::MidiOut& midi, bool verbose) {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    const char* home = std::getenv("HOME");
    const std::string cfg_path = std::string(home ? home : ".") + "/.config/xbox-dj-midi/config.json";
    xboxdj::Mapper mapper{xboxdj::load_config(cfg_path)};
    SDL_Gamepad* gp = nullptr;
    SDL_JoystickID gp_id = 0;
    auto adopt_first_gamepad = [&]() {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (ids != nullptr && count > 0) {
            gp = SDL_OpenGamepad(ids[0]);
            gp_id = ids[0];
        }
        SDL_free(ids);
    };
    adopt_first_gamepad();
    EventLog log;
    Uint64 last_draw = 0;
    Uint64 last_sub_check = 0;
    Uint64 last_tick = SDL_GetTicks();
    int subs = 0;
    xboxdj::GamepadInput in;
    xboxdj::HudTx hud; // UDP state broadcast for xbox-dj-hud (no-op if unused)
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
                if (gp == nullptr) adopt_first_gamepad();
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (gp != nullptr && e.gdevice.which == gp_id) {
                    SDL_CloseGamepad(gp);
                    gp = nullptr;
                    gp_id = 0;
                }
                break;
            default:
                break;
            }
        }
        in = xboxdj::GamepadInput{};
        if (gp != nullptr) read_gamepad(gp, in);
        // Real elapsed frame time for nav repeat + knob rate (~16-20 ms).
        const Uint64 now = SDL_GetTicks();
        int dt = static_cast<int>(now - last_tick);
        last_tick = now;
        if (dt > 100) dt = 100; // clamp hitches (window unfocused, etc.)
        const auto events = mapper.update(in, dt);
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
            log.push(ev.describe());
            if (verbose) {
                std::printf("%s\n", ev.describe().c_str());
                std::fflush(stdout);
            }
        }
        if (now - last_sub_check >= 1000) { // subscriber poll is an ioctl; keep it cheap
            last_sub_check = now;
            subs = midi.subscriber_count();
        }
        {
            const char* flash = mapper.button_active() ? "A"
                              : mapper.b_held() ? "B"
                              : mapper.x_held() ? "X"
                              : mapper.y_held() ? "Y" : "";
            hud.tick(mapper, gp != nullptr, flash, now);
        }
        if (!verbose && now - last_draw >= 50) { // ~20 fps dashboard
            last_draw = now;
            const char* name = gp != nullptr ? SDL_GetGamepadName(gp) : "none";
            draw_dashboard(mapper, log, gp != nullptr, name, subs,
                           midi.client_id(), midi.port_id());
        }
        SDL_Delay(15); // ~60 fps polling -> real dt ~16-20 ms
    }
    if (gp != nullptr) SDL_CloseGamepad(gp);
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
    std::printf("\nALSA sequencer ports:\n");
    const auto ports = xboxdj::MidiOut::list_ports();
    bool found = false;
    for (const auto& p : ports) {
        std::printf("  %d:%d '%s'%s\n", p.client, p.port, p.name.c_str(),
                    p.readable ? " [readable]" : "");
        if (p.name == "Xbox DJ MIDI" && p.readable) {
            found = true;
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
        "  --monitor              live Spatial Console v3.3 (37-node graph, default)\n"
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
    for (int i = 1; i < argc; ++i) {
        const std::string arg{argv[i]};
        if (arg == "--monitor") mode = Mode::Monitor;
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
            std::fprintf(stderr, "Failed to open ALSA sequencer port 'Xbox DJ MIDI': %s\n", err.c_str());
            return 1;
        }
        std::fprintf(stderr, "ALSA port ready: Xbox DJ MIDI (client %d, port %d)\n",
                     midi.client_id(), midi.port_id());
        const int rc = run_monitor(midi, mode == Mode::Verbose);
        midi.close();
        return rc;
    }
    }
    return 0;
}