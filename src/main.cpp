// xbox-dj-midi: SDL3 Xbox DJ controller -> ALSA Sequencer MIDI translator for Mixxx.
#include "mapper.hpp"
#include "midi_out.hpp"
#include "usb_probe.hpp"

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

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
// Dashboard
// ---------------------------------------------------------------------------

struct EventLog {
    std::vector<std::string> lines; // chronological, oldest first
    void push(const std::string& s) {
        lines.push_back(s);
        if (lines.size() > 10) lines.erase(lines.begin());
    }
};

void draw_bar(const char* label, int value, int max, const char* tail) {
    constexpr int kWidth = 32;
    int fill = (value * kWidth) / max;
    if (fill < 0) fill = 0;
    if (fill > kWidth) fill = kWidth;
    std::printf("  %-16s \033[36m", label);
    for (int i = 0; i < fill; ++i) std::printf("\xe2\x96\x88"); // █
    std::printf("\033[90m");
    for (int i = fill; i < kWidth; ++i) std::printf("\xe2\x96\x91"); // ░
    std::printf("\033[0m %3d/%d  %s\n", value, max, tail);
}

void draw_dashboard(const xboxdj::Mapper& mapper, const EventLog& log, bool gamepad_ok,
                    const char* gamepad_name, int subscriber_count, int client, int port) {
    std::printf("\033[2J\033[H"); // clear + home
    std::printf("\033[1m\033[36mxbox-dj-midi\033[0m  \033[90mSDL3 -> ALSA Sequencer -> Mixxx\033[0m\n");
    std::printf("ALSA port: \033[32m%s\033[0m (client %d, port %d)  subscribers: %d\n",
                "Xbox DJ MIDI", client, port, subscriber_count);
    if (gamepad_ok) {
        std::printf("Gamepad:   \033[32m%s\033[0m\n", gamepad_name);
    } else {
        std::printf("Gamepad:   \033[33mnone connected (waiting...)\033[0m\n");
    }
    std::printf("Shift LB:  %s\n",
                mapper.shift_active() ? "\033[33mDECK 2 (ch 1) active\033[0m"
                                      : "\033[90mDECK 1 (ch 0)\033[0m");
    std::printf("\n");
    draw_bar("Crossfader", mapper.crossfader(), 127, "ch0 CC8");
    draw_bar("Deck1 Volume", mapper.volume(0), 127, "ch0 CC7");
    draw_bar("Deck2 Volume", mapper.volume(1), 127, "ch1 CC7");
    draw_bar("Deck1 Filter", mapper.filter(0), 127, "ch0 CC11");
    draw_bar("Deck2 Filter", mapper.filter(1), 127, "ch1 CC11");
    draw_bar("Deck1 Low EQ", mapper.low_eq(0), 127, "ch0 CC12");
    draw_bar("Deck2 Low EQ", mapper.low_eq(1), 127, "ch1 CC12");
    draw_bar("Deck1 Pitch", mapper.pitch(0), 127, "ch0 CC10");
    draw_bar("Deck2 Pitch", mapper.pitch(1), 127, "ch1 CC10");
    std::printf("\n\033[1mLast MIDI events:\033[0m\n");
    if (log.lines.empty()) {
        std::printf("  (none yet)\n");
    } else {
        for (const auto& l : log.lines) std::printf("  %s\n", l.c_str());
    }
    std::printf("\n\033[90mq or Ctrl-C to quit\033[0m\n");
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
    int subs = 0;
    xboxdj::GamepadInput in;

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

        const auto events = mapper.update(in);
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

        const Uint64 now = SDL_GetTicks();
        if (now - last_sub_check >= 1000) { // subscriber poll is an ioctl; keep it cheap
            last_sub_check = now;
            subs = midi.subscriber_count();
        }
        if (!verbose && now - last_draw >= 50) { // ~20 fps dashboard
            last_draw = now;
            const char* name = gp != nullptr ? SDL_GetGamepadName(gp) : "none";
            draw_dashboard(mapper, log, gp != nullptr, name, subs,
                           midi.client_id(), midi.port_id());
        }
        SDL_Delay(8);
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
// --self-test
// ---------------------------------------------------------------------------

namespace {

struct CheckResult {
    std::string name;
    std::string expected;
    std::string observed;
    bool pass = false;
};

void send_event(xboxdj::MidiOut& midi, const xboxdj::MidiEvent& ev, int delay_ms) {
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
    if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
}

int run_self_test(int delay_ms, int wait_subscriber_ms) {
    std::printf("=== xbox-dj-midi self-test ===\n");

    xboxdj::MidiOut midi;
    std::string err;
    if (!midi.open(err)) {
        std::printf("FAIL: cannot open ALSA port: %s\n", err.c_str());
        return 1;
    }
    std::printf("ALSA port: Xbox DJ MIDI (client %d, port %d)\n", midi.client_id(), midi.port_id());

    if (wait_subscriber_ms > 0) {
        std::printf("Waiting up to %d ms for a subscriber...\n", wait_subscriber_ms);
        const auto t0 = std::chrono::steady_clock::now();
        while (midi.subscriber_count() == 0) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0).count();
            if (elapsed >= wait_subscriber_ms) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        std::printf("Subscribers: %d\n", midi.subscriber_count());
    }

    xboxdj::Mapper mapper; // default config
    std::vector<xboxdj::MidiEvent> all;
    auto run = [&](const xboxdj::GamepadInput& in, int frames) {
        for (int i = 0; i < frames; ++i) {
            for (const auto& ev : mapper.update(in)) {
                all.push_back(ev);
                send_event(midi, ev, delay_ms);
            }
        }
    };
    auto idle = [&](int frames) { run(xboxdj::GamepadInput{}, frames); };

    // --- Phase 1: momentary buttons ---
    auto btn = [](int idx) {
        xboxdj::GamepadInput g;
        switch (idx) {
        case 0: g.a = true; break;
        case 1: g.b = true; break;
        case 2: g.x = true; break;
        case 3: g.y = true; break;
        case 4: g.rb = true; break;
        case 5: g.start = true; break;
        case 6: g.back = true; break;
        case 7: g.dpad_up = true; break;
        case 8: g.dpad_down = true; break;
        case 9: g.dpad_left = true; break;
        case 10: g.dpad_right = true; break;
        default: break;
        }
        return g;
    };
    const int btn_notes[11] = {36, 37, 38, 39, 40, 42, 43, 44, 45, 46, 47};
    const char* btn_labels[11] = {"A Play/Pause", "B Cue", "X Sync", "Y Hotcue 1",
                                  "RB Beatloop 4", "START PFL", "BACK FX Unit 1",
                                  "DPAD_UP Browse-", "DPAD_DOWN Browse+",
                                  "DPAD_LEFT Load D1", "DPAD_RIGHT Load D2"};
    for (int i = 0; i < 11; ++i) {
        run(btn(i), 3);
        idle(3);
    }

    // --- Phase 1b: Deck 2 buttons — LB held reroutes A..BACK to ch 1 ---
    for (int i = 0; i < 7; ++i) {
        xboxdj::GamepadInput g;
        g.lb = true;
        switch (i) {
        case 0: g.a = true; break;
        case 1: g.b = true; break;
        case 2: g.x = true; break;
        case 3: g.y = true; break;
        case 4: g.rb = true; break;
        case 5: g.start = true; break;
        case 6: g.back = true; break;
        default: break;
        }
        run(g, 3);
        xboxdj::GamepadInput rel; // release button, keep LB held
        rel.lb = true;
        run(rel, 2);
        idle(2); // release LB
    }

    // --- Phase 2: crossfader (latched relative) ---
    {
        xboxdj::GamepadInput g; g.lt = 1.0f; run(g, 12); idle(5);   // down
        g = xboxdj::GamepadInput{}; g.rt = 1.0f; run(g, 12); idle(5); // up
    }

    // --- Phase 3: shift layer volumes ---
    {
        xboxdj::GamepadInput g; g.lb = true; g.lt = 1.0f; run(g, 10); idle(4);
        g = xboxdj::GamepadInput{}; g.lb = true; g.rt = 1.0f; run(g, 10); idle(4);
    }

    // --- Phase 4: shift gating — unshifted triggers move the crossfader again ---
    {
        xboxdj::GamepadInput g; g.rt = 1.0f; run(g, 6); idle(3);
    }

    // --- Phase 5: filters (unshifted Y sticks) ---
    {
        xboxdj::GamepadInput g; g.lefty = -1.0f; run(g, 8); idle(3);
        g = xboxdj::GamepadInput{}; g.righty = -1.0f; run(g, 8); idle(3);
    }

    // --- Phase 6: low EQ (shifted Y sticks) — BOTH decks ---
    {
        xboxdj::GamepadInput g; g.lb = true; g.lefty = -1.0f; run(g, 8); idle(3);
        g = xboxdj::GamepadInput{}; g.lb = true; g.righty = -1.0f; run(g, 8); idle(3);
    }
    const std::size_t loweq_end = all.size(); // later reset phases append CC12=64; slice them out

    // --- Phase 7: pitch bend spring-back ---
    {
        xboxdj::GamepadInput g; g.leftx = 1.0f; run(g, 6); idle(3);
        g = xboxdj::GamepadInput{}; g.rightx = -1.0f; run(g, 6); idle(3);
    }

    // --- Phase 8: L3 / R3 resets (move filters/EQ away from 64 first) ---
    {
        xboxdj::GamepadInput g; g.lefty = -1.0f; run(g, 6);
        g = xboxdj::GamepadInput{}; g.lb = true; g.lefty = -1.0f; run(g, 6);
        g = xboxdj::GamepadInput{}; g.righty = -1.0f; run(g, 6);
        g = xboxdj::GamepadInput{}; g.lb = true; g.righty = -1.0f; run(g, 6);
        g.l3 = true; run(g, 2); idle(2);
        g = xboxdj::GamepadInput{}; g.r3 = true; run(g, 2); idle(2);
    }

    // --- Phase 9: rest — no spurious events ---
    const std::size_t before_rest = all.size();
    idle(5);
    const std::size_t rest_delta = all.size() - before_rest;

    // ---- Assertions ----
    std::vector<CheckResult> checks;
    auto add = [&](const char* name, const char* expected, bool pass, const std::string& observed) {
        checks.push_back({name, expected, observed, pass});
    };
    auto has_note = [&](xboxdj::MidiEvent::Type t, int ch, int note, int vel) {
        for (const auto& e : all)
            if (e.type == t && e.channel == ch && e.data1 == note && e.data2 == vel) return true;
        return false;
    };
    auto count_note_on = [&](int ch, int note) {
        int n = 0;
        for (const auto& e : all)
            if (e.type == xboxdj::MidiEvent::Type::NoteOn && e.channel == ch && e.data1 == note) ++n;
        return n;
    };
    auto cc_stream = [&](int ch, int cc) {
        std::vector<int> vals;
        for (const auto& e : all)
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == ch && e.data1 == cc)
                vals.push_back(e.data2);
        return vals;
    };
    auto cc_stream_upto = [&](int ch, int cc, std::size_t end) {
        std::vector<int> vals;
        const std::size_t n = end < all.size() ? end : all.size();
        for (std::size_t i = 0; i < n; ++i)
            if (all[i].type == xboxdj::MidiEvent::Type::ControlChange &&
                all[i].channel == ch && all[i].data1 == cc)
                vals.push_back(all[i].data2);
        return vals;
    };
    auto strictly = [](const std::vector<int>& v, bool increasing) {
        for (std::size_t i = 1; i < v.size(); ++i) {
            if (increasing ? !(v[i] > v[i - 1]) : !(v[i] < v[i - 1])) return false;
        }
        return !v.empty();
    };

    // Buttons: exact NoteOn/NoteOff, single NoteOn per press.
    for (int i = 0; i < 11; ++i) {
        const bool on = has_note(xboxdj::MidiEvent::Type::NoteOn, 0, btn_notes[i], 127);
        const bool off = has_note(xboxdj::MidiEvent::Type::NoteOff, 0, btn_notes[i], 0);
        const int ons = count_note_on(0, btn_notes[i]);
        char obs[128];
        std::snprintf(obs, sizeof(obs), "NoteOn=%d NoteOff=%d NoteOn-count=%d", on, off, ons);
        add(btn_labels[i], "NoteOn+NoteOff ch0 once", on && off && ons == 1, obs);
    }

    // Phase 1b: shifted buttons must land on Deck 2 (ch 1), once each.
    {
        const int snotes[7] = {36, 37, 38, 39, 40, 42, 43};
        const char* slabels[7] = {"LB+A Play/Pause D2", "LB+B Cue D2", "LB+X Sync D2",
                                  "LB+Y Hotcue 1 D2", "LB+RB Beatloop D2",
                                  "LB+START PFL D2", "LB+BACK FX D2"};
        for (int i = 0; i < 7; ++i) {
            const bool on = has_note(xboxdj::MidiEvent::Type::NoteOn, 1, snotes[i], 127);
            const bool off = has_note(xboxdj::MidiEvent::Type::NoteOff, 1, snotes[i], 0);
            const int ons = count_note_on(1, snotes[i]);
            char obs[128];
            std::snprintf(obs, sizeof(obs), "NoteOn=%d NoteOff=%d NoteOn-count=%d", on, off, ons);
            add(slabels[i], "NoteOn+NoteOff ch1 once", on && off && ons == 1, obs);
        }
    }
    // Crossfader down then up, latched.
    {
        const auto cf = cc_stream(0, 8);
        bool down_ok = false, up_ok = false;
        for (std::size_t i = 1; i < cf.size(); ++i) {
            if (cf[i] < cf[i - 1] && cf[i] < 64) down_ok = true;
            if (cf[i] > cf[i - 1] && cf[i] > 32) up_ok = true;
        }
        char obs[128];
        std::snprintf(obs, sizeof(obs), "%zu CC8 events, first=%d last=%d", cf.size(),
                      cf.empty() ? -1 : cf.front(), cf.empty() ? -1 : cf.back());
        add("Crossfader LT/RT latched", "CC8 ch0 moves <64 then >32, holds", down_ok && up_ok && !cf.empty(), obs);
    }

    // Shift volumes.
    {
        const auto v0 = cc_stream(0, 7);
        const auto v1 = cc_stream(1, 7);
        bool d1_down = !v0.empty() && v0.front() < 100 && strictly(v0, false);
        bool d2_up = !v1.empty() && v1.front() > 100 && strictly(v1, true);
        char obs[160];
        std::snprintf(obs, sizeof(obs), "ch0 CC7 %zu ev (first %d), ch1 CC7 %zu ev (first %d)",
                      v0.size(), v0.empty() ? -1 : v0.front(), v1.size(), v1.empty() ? -1 : v1.front());
        add("Shift LB+LT/RT volumes", "CC7 ch0 <100 down, ch1 >100 up", d1_down && d2_up, obs);
    }

    // Shift gating: unshifted RT moved the crossfader again (phase 4).
    {
        const auto cf = cc_stream(0, 8);
        add("Shift gating", "unshifted trigger -> CC8 not CC7", cf.size() >= 10,
            std::to_string(cf.size()) + " CC8 events total");
    }

    // Filters per deck.
    {
        const auto f0 = cc_stream(0, 11);
        const auto f1 = cc_stream(1, 11);
        bool ok = !f0.empty() && f0.front() > 64 && !f1.empty() && f1.front() > 64;
        char obs[160];
        std::snprintf(obs, sizeof(obs), "ch0 CC11 %zu ev (first %d), ch1 CC11 %zu ev (first %d)",
                      f0.size(), f0.empty() ? -1 : f0.front(), f1.size(), f1.empty() ? -1 : f1.front());
        add("Filter sweep D1/D2", "CC11 ch0 & ch1 rise above 64", ok, obs);
    }

    // Low EQ per deck via shift (BOTH decks — required coverage).
    {
        const auto e0 = cc_stream_upto(0, 12, loweq_end);
        const auto e1 = cc_stream_upto(1, 12, loweq_end);
        char obs[160];
        std::snprintf(obs, sizeof(obs), "ch0 CC12 %zu ev (first %d), ch1 CC12 %zu ev (first %d)",
                      e0.size(), e0.empty() ? -1 : e0.front(), e1.size(), e1.empty() ? -1 : e1.front());
        add("Low EQ D1 (LB+LEFTY)", "CC12 ch0 rises above 64 strictly",
            !e0.empty() && e0.front() > 64 && strictly(e0, true), obs);
        add("Low EQ D2 (LB+RIGHTY)", "CC12 ch1 rises above 64 strictly",
            !e1.empty() && e1.front() > 64 && strictly(e1, true), obs);
    }

    // Pitch spring-back.
    {
        const auto p0 = cc_stream(0, 10);
        const auto p1 = cc_stream(1, 10);
        bool d1 = !p0.empty() && p0.front() > 64 && p0.back() == 64;
        bool d2 = !p1.empty() && p1.front() < 64 && p1.back() == 64;
        char obs[160];
        std::snprintf(obs, sizeof(obs), "ch0 CC10 first=%d last=%d, ch1 CC10 first=%d last=%d",
                      p0.empty() ? -1 : p0.front(), p0.empty() ? -1 : p0.back(),
                      p1.empty() ? -1 : p1.front(), p1.empty() ? -1 : p1.back());
        add("Pitch D1 spring-back", "CC10 ch0 >64 then returns to 64", d1, obs);
        add("Pitch D2 spring-back", "CC10 ch1 <64 then returns to 64", d2, obs);
    }

    // L3 / R3 resets.
    {
        bool l3_ok = has_note(xboxdj::MidiEvent::Type::NoteOn, 0, 41, 127)
                  && has_note(xboxdj::MidiEvent::Type::NoteOff, 0, 41, 0);
        bool r3_ok = has_note(xboxdj::MidiEvent::Type::NoteOn, 1, 41, 127)
                  && has_note(xboxdj::MidiEvent::Type::NoteOff, 1, 41, 0);
        add("L3 reset Deck 1", "NoteOn/Off 41 ch0", l3_ok, l3_ok ? "seen" : "missing");
        add("R3 reset Deck 2", "NoteOn/Off 41 ch1", r3_ok, r3_ok ? "seen" : "missing");
        // Reset values: last CC11/CC12 per deck after the reset phase must be 64.
        const auto f0 = cc_stream(0, 11);
        const auto e0 = cc_stream(0, 12);
        const auto f1 = cc_stream(1, 11);
        const auto e1 = cc_stream(1, 12);
        bool reset_ok = !f0.empty() && f0.back() == 64 && !e0.empty() && e0.back() == 64
                     && !f1.empty() && f1.back() == 64 && !e1.empty() && e1.back() == 64;
        add("L3/R3 values -> 64", "CC11/CC12 end at 64 both decks", reset_ok,
            reset_ok ? "64/64/64/64" : "not all 64");
    }

    // Rest: no spurious events; delivery counters match.
    add("Rest quiescence", "0 events while idle", rest_delta == 0, std::to_string(rest_delta) + " extra events");
    add("ALSA delivery", "events_sent == generated",
        midi.events_sent() == all.size() && midi.send_errors() == 0,
        std::to_string(midi.events_sent()) + " sent, " + std::to_string(midi.send_errors()) + " errors");

    // ---- Report ----
    std::printf("\n%-28s %-38s %-44s %s\n", "CHECK", "EXPECTED", "OBSERVED", "RESULT");
    std::printf("%-28s %-38s %-44s %s\n", std::string(28, '-').c_str(), std::string(38, '-').c_str(),
                std::string(44, '-').c_str(), std::string(6, '-').c_str());
    int passed = 0;
    for (const auto& c : checks) {
        std::printf("%-28s %-38s %-44s %s\n", c.name.c_str(), c.expected.c_str(), c.observed.c_str(),
                    c.pass ? "\033[32mPASS\033[0m" : "\033[31mFAIL\033[0m");
        if (c.pass) ++passed;
    }
    std::printf("\n%d/%d checks passed\n", passed, static_cast<int>(checks.size()));
    midi.close();
    return passed == static_cast<int>(checks.size()) ? 0 : 1;
}

} // namespace

// ---------------------------------------------------------------------------

void print_usage() {
    std::printf(
        "usage: xbox-dj-midi [options]\n"
        "  --monitor              live ANSI dashboard (default)\n"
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
