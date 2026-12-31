// xbox-dj-hud — Turn B: fullscreen transparent click-through Cairo overlay
// that highlights the focused control of the 45-node Xbox DJ spatial console
// directly on the Mixxx LateNight window.
//
// Rendering model
// ---------------
// GTK4 + gtk4-layer-shell surface in the OVERLAY layer, anchored to all four
// edges with zero margins and exclusive zone -1, so the Cairo snapshot covers
// the whole monitor and Cairo (0,0) == monitor (0,0) (no panel offset).
// An EMPTY input region (re-applied on realize and on map) makes 100% of the
// mouse clicks fall through to Mixxx underneath; keyboard mode is NONE.
//
// Tracking (every ~120 ms via the Hyprland IPC unix socket
// $XDG_RUNTIME_DIR/hypr/$HYPRLAND_INSTANCE_SIGNATURE/.socket.sock)
// ---------------------------------------------------------------------------
// j/activeworkspace + j/clients + j/monitors locate org.mixxx.Mixxx and give
// its logical rect (win_x, win_y, win_w, win_h) relative to its monitor plus
// the monitor scale. Observed on this box (Hyprland 0.57.2, 3440x1440@1.6):
// j/clients at/size are LOGICAL px (a tiled chrome sits at 12,12 with size
// 2126x846: gaps_out 10 + border 2 = 12 margin, 2126 + 2*12 = 2150 = logical
// width), while j/monitors width/height are PHYSICAL px (3440) and are
// divided by scale here.
//
// Strict auto-hide (fixes the stuck top-left overlay)
// ---------------------------------------------------
// The canvas is drawn completely transparent whenever ANY of these holds:
//   (a) no mapped org.mixxx.Mixxx client exists (Mixxx not running),
//   (b) mixxx_ws_id != active_ws_id (Mixxx on another workspace),
//   (c) no UDP state packet arrived from xbox-dj-midi in the last 2000 ms.
//
// Layout (~/.config/xbox-dj-midi/hud_layout.json, reloaded on mtime change)
// ------------------------------------------------------------------------
// 37 control boxes. x = win_x + ax*eff_w + dx, where eff_w = max(win_w, 1280)
// so a narrower tiled client still hits the two-width calibration (ax 0 /
// 0.5 / 1 are left / center / right; other ax values are the two-width fit).
// y = win_y + dy + ay*(win_h - ref_h) + menubar_dy, unless
// ~/.mixxx/mixxx.cfg hide_menubar is 1 (then the menu term is 0). ay and
// ref_h come from _window (defaults 0 and 846). menubar_dy falls back to
// floating_dy. That inset is the Qt menu bar (21 px here) on both tiled and
// floating clients. Hyprland's hyprbars titlebar is drawn above j/clients
// at/size, so it is not added again.
//
// Highlight + floating tag
// ------------------------
// Soft outer glow (three fading strokes) plus a crisp 2.75 px rounded-rect
// border around the focused control: cyan #22d3ee D1, orange #fb923c D2,
// purple #a78bfa master; green #4ade80 while A/B/Y is held; red #f87171 on
// CLR HC* events; gold #facc15 on RESET D1/D2 — during a reset all seven
// knobs of that deck light up gold simultaneously.
// A compact dark translucent tag docks just above the highlight box (below
// when near the top edge): "VOL D1 79%" plus a mini level bar on knobs,
// "A: Press  R3: Clear" on hotcues, "A: Press" on other buttons, and
// "X: Loop Size" while X is held.
//
// UDP state protocol (unchanged): single-line JSON snapshots on
// 127.0.0.1:45821 produced by xbox-dj-midi's HudTx (src/hud_tx.cpp).
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <glib-unix.h>
#include <json-glib/json-glib.h>
#include <pango/pangocairo.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace {

constexpr int kHudPort = 45821;
constexpr int kPollMs = 120;                        // Hyprland IPC / layout poll
constexpr unsigned long long kUdpTimeoutMs = 2000;  // auto-hide after silence
constexpr unsigned long long kSplitterProbeMs = 1500; // auto-lock WaveformSplitter grip
constexpr double kBorderPx = 2.75;                  // crisp highlight border

struct Rgb {
    double r, g, b;
};
constexpr Rgb kCyan  {0x22 / 255.0, 0xd3 / 255.0, 0xee / 255.0}; // #22d3ee D1
constexpr Rgb kBlue  {0.22, 0.56, 1.00};                         // electric blue D3
constexpr Rgb kOrange{0xfb / 255.0, 0x92 / 255.0, 0x3c / 255.0}; // #fb923c D2
constexpr Rgb kAmber {1.00, 0.82, 0.15};                         // gold/yellow D4
constexpr Rgb kPurple{0xa7 / 255.0, 0x8b / 255.0, 0xfa / 255.0}; // #a78bfa master
constexpr Rgb kGreen {0x4a / 255.0, 0xde / 255.0, 0x80 / 255.0}; // #4ade80 A/B/Y
constexpr Rgb kRed   {0xf8 / 255.0, 0x71 / 255.0, 0x71 / 255.0}; // #f87171 CLR HC*
constexpr Rgb kGold  {0xfa / 255.0, 0xcc / 255.0, 0x15 / 255.0}; // #facc15 RESET

Rgb deck_color(int deck) {
    switch (deck) {
    case 1: return kCyan;
    case 3: return kBlue;
    case 2: return kOrange;
    case 4: return kAmber;
    default: return kPurple;
    }
}

unsigned long long now_ms() {
    return static_cast<unsigned long long>(g_get_monotonic_time() / 1000);
}

bool dbg() {
    return g_getenv("XBOX_DJ_HUD_DEBUG") != nullptr;
}

// ---------------------------------------------------------------------------
// UDP state snapshot (protocol produced by src/hud_tx.cpp)
// ---------------------------------------------------------------------------
struct HudState {
    bool connected = false;
    int deck = 1;          // 1..4 or 0 (master / crossfader)
    std::string id;        // node id, e.g. "D1_VOL" / "D3_VOL" / "CROSSFADER"
    std::string label;     // e.g. "Vol D1"
    std::string kind;      // "knob" | "btn"
    int value = 0;         // latched knob value 0..127
    int pct = 0;           // value as percent
    int xfade = 64;
    bool x_loop = false;   // X held (loop-size mode)
    std::string flash;     // held face button: "A" / "B" / "X" / "Y" / ""
    std::string event;     // timed event: "RESET D1", "CLR HC3", "LIB BUSY", ...
    std::string up, down, left, right;
    bool lib_mode = false;
    int lib_stage = 0; // 0 off, 1 sidebar, 2 tracks, 3 deck pick
    int lib_deck = 1;  // deck the picker will load (1..4)
    int scratch = 0;   // 0 none, 1..4 deck being scratched
    int ovr_deck = 0;  // 0 none, 1..4 deck targeted by held bumper
    bool vol_swap = false; // LB+RB dual-volume lever swap
    int dual_cc = 0;       // 0 none, 2 hi eq, 3 mid eq, 4 lo eq, 7 vol
    int dual_left = 100;
    int dual_right = 100;
    int lb_deck = 1;
    int rb_deck = 2;
    int dual_l_deck = 1;
    int dual_r_deck = 2;
    bool has_four_deck = false;
    bool four_deck = false;
    int left_deck = 1;
    int right_deck = 2;
    int lb_vol = 100;
    int rb_vol = 100;
    int d1_vol = 100;
    int d2_vol = 100;
};

HudState g_state;
HudState g_state2;
bool g_two_player = false;
unsigned long long g_last_udp_ms = 0;
GtkWidget* g_area = nullptr;
bool g_was_visible = false;

// Locate a key's value, tolerating whitespace after the colon so senders may
// emit pretty-printed JSON (hud_tx itself sends compact).
const char* json_val(const char* json, const char* key) {
    const std::string pat = std::string("\"") + key + "\":";
    const char* p = std::strstr(json, pat.c_str());
    if (p == nullptr) return nullptr;
    p += pat.size();
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

bool json_bool(const char* json, const char* key) {
    const char* p = json_val(json, key);
    return p != nullptr && std::strncmp(p, "true", 4) == 0;
}

int json_int(const char* json, const char* key, int dflt) {
    const char* p = json_val(json, key);
    if (p == nullptr) return dflt;
    return std::atoi(p);
}

void json_str(const char* json, const char* key, std::string& out) {
    out.clear();
    const char* p = json_val(json, key);
    if (p == nullptr || *p != '"') return;
    while (*++p != '\0' && *p != '"') out.push_back(*p);
}

void parse_player_fields(const char* json, HudState& st, int dflt_lb, int dflt_rb) {
    st.connected = json_bool(json, "connected");
    st.deck = json_int(json, "deck", st.deck);
    st.value = json_int(json, "value", st.value);
    st.pct = json_int(json, "pct", st.value * 100 / 127);
    st.xfade = json_int(json, "xfade", st.xfade);
    st.x_loop = json_bool(json, "x_loop");
    json_str(json, "id", st.id);
    json_str(json, "label", st.label);
    json_str(json, "kind", st.kind);
    json_str(json, "flash", st.flash);
    json_str(json, "event", st.event);
    json_str(json, "up", st.up);
    json_str(json, "down", st.down);
    json_str(json, "left", st.left);
    json_str(json, "right", st.right);
    st.lib_mode = json_bool(json, "lib_mode");
    if (json_val(json, "lib_stage") == nullptr)
        st.lib_stage = st.lib_mode ? 2 : 0;
    else
        st.lib_stage = json_int(json, "lib_stage", 0);
    st.lib_deck = json_int(json, "lib_deck", st.deck);
    st.scratch = json_int(json, "scratch", 0);
    st.ovr_deck = json_int(json, "ovr_deck", 0);
    st.vol_swap = json_bool(json, "vol_swap");
    st.has_four_deck = (json_val(json, "four_deck") != nullptr);
    st.four_deck = json_bool(json, "four_deck");
    st.left_deck = json_int(json, "left_deck", 1);
    st.right_deck = json_int(json, "right_deck", 2);
    st.lb_deck = json_int(json, "lb_deck", dflt_lb);
    st.rb_deck = json_int(json, "rb_deck", dflt_rb);
    st.dual_l_deck = json_int(json, "dual_l_deck", st.lb_deck);
    st.dual_r_deck = json_int(json, "dual_r_deck", st.rb_deck);
    st.d1_vol = json_int(json, "d1_vol", st.d1_vol);
    st.d2_vol = json_int(json, "d2_vol", st.d2_vol);
    st.lb_vol = json_int(json, "lb_vol", st.d1_vol);
    st.rb_vol = json_int(json, "rb_vol", st.d2_vol);
    st.dual_cc = json_int(json, "dual_cc", st.vol_swap ? 7 : 0);
    st.dual_left = json_int(json, "dual_left", st.lb_vol);
    st.dual_right = json_int(json, "dual_right", st.rb_vol);
}

void parse_state(const char* json) {
    std::string mode;
    json_str(json, "mode", mode);
    g_two_player = (mode == "2p");
    parse_player_fields(json, g_state, g_two_player ? 3 : 1, g_two_player ? 1 : 2);

    if (g_two_player) {
        const char* p2 = json_val(json, "p2");
        if (p2 != nullptr && *p2 == '{') {
            const char* end = std::strchr(p2, '}');
            if (end != nullptr) {
                std::string sub(p2, static_cast<std::size_t>(end - p2 + 1));
                parse_player_fields(sub.c_str(), g_state2, 2, 4);
            }
        }
    } else {
        g_state2 = HudState{};
    }
}

// ---------------------------------------------------------------------------
// Control-box layout (37 entries), reloaded when the file mtime changes
// ---------------------------------------------------------------------------
struct CtrlBox {
    double ax = 0; // 0 left, 0.5 center, 1 right, or a two-width fraction
    double dx = 0, dy = 0, w = 0, h = 0;
};

std::unordered_map<std::string, CtrlBox> g_layout;
std::unordered_map<std::string, CtrlBox> g_layout_4deck;
double g_menubar_dy = 0;   // Qt menu-bar inset; 0 while Mixxx hides the bar
double g_splitter_dy = 0;  // auto-locked WaveformSplitter offset relative to baseline
double g_window_ref_h = 846.0;
double g_window_ay = 0.0;
bool g_hide_menubar = false;
bool g_show_4decks = false;
struct stat g_layout_st{};
bool g_layout_st_valid = false;
struct stat g_layout4_st{};
bool g_layout4_st_valid = false;
struct stat g_mixxx_cfg_st{};
bool g_mixxx_cfg_st_valid = false;

std::string layout_path() {
    const char* home = g_get_home_dir();
    return home ? std::string(home) + "/.config/xbox-dj-midi/hud_layout.json"
                : std::string();
}

std::string layout4_path() {
    const char* home = g_get_home_dir();
    return home ? std::string(home) + "/.config/xbox-dj-midi/hud_layout_4deck.json"
                : std::string();
}

bool load_layout_into(const std::string& path,
                      std::unordered_map<std::string, CtrlBox>& target,
                      bool update_window_meta) {
    GError* err = nullptr;
    JsonParser* parser = json_parser_new();
    if (!json_parser_load_from_file(parser, path.c_str(), &err)) {
        if (dbg() && err) g_printerr("xbox-dj-hud: layout parse: %s\n", err->message);
        g_clear_error(&err);
        g_object_unref(parser);
        return false;
    }
    JsonNode* root_node = json_parser_get_root(parser);
    JsonObject* root = root_node && JSON_NODE_HOLDS_OBJECT(root_node)
                            ? json_node_get_object(root_node) : nullptr;
    std::unordered_map<std::string, CtrlBox> next;
    if (root != nullptr) {
        GList* members = json_object_get_members(root);
        for (GList* l = members; l != nullptr; l = l->next) {
            const char* name = static_cast<const char*>(l->data);
            if (name == nullptr) continue;
            // "_window" is not a control. menubar_dy falls back to floating_dy.
            if (name[0] == '_') {
                if (update_window_meta) {
                    JsonObject* meta = json_object_get_object_member(root, name);
                    if (meta != nullptr && std::strcmp(name, "_window") == 0) {
                        if (json_object_has_member(meta, "ref_h"))
                            g_window_ref_h = json_object_get_double_member(meta, "ref_h");
                        if (json_object_has_member(meta, "ay"))
                            g_window_ay = json_object_get_double_member(meta, "ay");
                        if (json_object_has_member(meta, "menubar_dy"))
                            g_menubar_dy = json_object_get_double_member(meta, "menubar_dy");
                        else if (json_object_has_member(meta, "floating_dy"))
                            g_menubar_dy = json_object_get_double_member(meta, "floating_dy");
                    }
                }
                continue;
            }
            JsonObject* box = json_object_get_object_member(root, name);
            if (box == nullptr) continue;
            CtrlBox b;
            if (json_object_has_member(box, "ax")) {
                b.ax = json_object_get_double_member(box, "ax");
            } else if (json_object_has_member(box, "anchor")) {
                const char* anchor = json_object_get_string_member(box, "anchor");
                if (anchor != nullptr && std::strcmp(anchor, "center") == 0) b.ax = 0.5;
                else if (anchor != nullptr && std::strcmp(anchor, "right") == 0) b.ax = 1.0;
            }
            if (json_object_has_member(box, "dx")) b.dx = json_object_get_double_member(box, "dx");
            if (json_object_has_member(box, "dy")) b.dy = json_object_get_double_member(box, "dy");
            if (json_object_has_member(box, "w")) b.w = json_object_get_double_member(box, "w");
            if (json_object_has_member(box, "h")) b.h = json_object_get_double_member(box, "h");
            next.emplace(name, b);
        }
        g_list_free(members);
    }
    g_object_unref(parser);
    if (next.empty()) return false;
    target = std::move(next);
    if (dbg()) g_print("xbox-dj-hud: layout %zu boxes from %s\n", target.size(), path.c_str());
    return true;
}

bool using_4deck_layout() {
    if (!g_two_player && g_state.has_four_deck)
        return g_state.four_deck && !g_layout_4deck.empty();
    return (g_show_4decks || g_state.four_deck) && !g_layout_4deck.empty();
}

const CtrlBox* find_box(const std::string& id) {
    const bool use_4 = using_4deck_layout();
    if (use_4) {
        auto it = g_layout_4deck.find(id);
        if (it != g_layout_4deck.end()) return &it->second;
    }
    auto it = g_layout.find(id);
    if (it != g_layout.end()) return &it->second;
    // Fallback for D3_*/D4_* onto D1_*/D2_* if 4-deck layout isn't calibrated yet.
    if (id.size() > 3 && (id.rfind("D3_", 0) == 0 || id.rfind("D4_", 0) == 0)) {
        std::string fb = id;
        fb[1] = (id[1] == '3') ? '1' : '2';
        if (use_4) {
            auto it4 = g_layout_4deck.find(fb);
            if (it4 != g_layout_4deck.end()) return &it4->second;
        }
        auto it2 = g_layout.find(fb);
        if (it2 != g_layout.end()) return &it2->second;
    }
    return nullptr;
}

void check_layout() {
    const std::string path = layout_path();
    if (!path.empty()) {
        struct stat st{};
        if (::stat(path.c_str(), &st) != 0) {
            g_layout_st_valid = false;
        } else {
            const bool changed = !g_layout_st_valid || st.st_mtime != g_layout_st.st_mtime ||
                                 st.st_mtim.tv_nsec != g_layout_st.st_mtim.tv_nsec;
            if (changed) {
                g_layout_st = st;
                g_layout_st_valid = true;
                if (load_layout_into(path, g_layout, true) && g_area != nullptr)
                    gtk_widget_queue_draw(g_area);
            }
        }
    }
    const std::string path4 = layout4_path();
    if (!path4.empty()) {
        struct stat st{};
        if (::stat(path4.c_str(), &st) != 0) {
            g_layout4_st_valid = false;
            g_layout_4deck.clear();
        } else {
            const bool changed = !g_layout4_st_valid || st.st_mtime != g_layout4_st.st_mtime ||
                                 st.st_mtim.tv_nsec != g_layout4_st.st_mtim.tv_nsec;
            if (changed) {
                g_layout4_st = st;
                g_layout4_st_valid = true;
                if (load_layout_into(path4, g_layout_4deck, false) && g_area != nullptr)
                    gtk_widget_queue_draw(g_area);
            }
        }
    }
}

// Reads [Config] hide_menubar and [Skin] show_4decks from mixxx.cfg.
void read_mixxx_cfg_flags(const std::string& path, bool& hide_menubar, bool& show_4decks) {
    hide_menubar = false;
    show_4decks = false;
    FILE* f = std::fopen(path.c_str(), "r");
    if (f == nullptr) return;
    char line[512];
    int section = 0; // 1 = [Config], 2 = [Skin]
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') continue;
        if (*p == '[') {
            if (std::strncmp(p, "[Config]", 8) == 0) section = 1;
            else if (std::strncmp(p, "[Skin]", 6) == 0) section = 2;
            else section = 0;
            continue;
        }
        auto match_bool = [](const char* ln, const char* key, bool& out) {
            const std::size_t n = std::strlen(key);
            if (std::strncmp(ln, key, n) != 0) return;
            const char sep = ln[n];
            if (sep != ' ' && sep != '\t' && sep != '=' && sep != '\0' && sep != '\n' && sep != '\r')
                return;
            ln += n;
            while (*ln == ' ' || *ln == '\t' || *ln == '=') ++ln;
            out = (*ln == '1');
        };
        if (section == 1) match_bool(p, "hide_menubar", hide_menubar);
        else if (section == 2) match_bool(p, "show_4decks", show_4decks);
    }
    std::fclose(f);
}

std::string mixxx_cfg_path() {
    const char* home = g_get_home_dir();
    return home ? std::string(home) + "/.mixxx/mixxx.cfg" : std::string();
}

// Stat every poll; re-read the cfg only when its mtime changes.
void check_mixxx_cfg() {
    const std::string path = mixxx_cfg_path();
    if (path.empty()) {
        g_hide_menubar = false;
        g_show_4decks = false;
        return;
    }
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) {
        g_mixxx_cfg_st_valid = false;
        g_hide_menubar = false;
        g_show_4decks = false;
        return;
    }
    const bool changed = !g_mixxx_cfg_st_valid || st.st_mtime != g_mixxx_cfg_st.st_mtime ||
                         st.st_mtim.tv_nsec != g_mixxx_cfg_st.st_mtim.tv_nsec;
    if (!changed) return;
    g_mixxx_cfg_st = st;
    g_mixxx_cfg_st_valid = true;
    read_mixxx_cfg_flags(path, g_hide_menubar, g_show_4decks);
}

// ---------------------------------------------------------------------------
// Hyprland IPC
// ---------------------------------------------------------------------------
struct HyprState {
    bool ok = false;          // last poll completed
    bool have_mixxx = false;  // a mapped org.mixxx.Mixxx client exists
    bool floating = false;    // j/clients "floating" of the tracked main window
    int mixxx_ws = -1;
    int active_ws = -1;
    double win_x = 0, win_y = 0, win_w = 0, win_h = 0; // logical, monitor-relative
    double mon_x = 0, mon_y = 0;                       // monitor origin in global logical px
    double scale = 1.0;
    int mon_w_log = 0, mon_h_log = 0; // monitor size in logical px (tag clamping)
};
HyprState g_hypr;

std::string hypr_socket_path() {
    const char* dir = g_getenv("XDG_RUNTIME_DIR");
    const char* sig = g_getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (dir == nullptr || sig == nullptr) return {};
    return std::string(dir) + "/hypr/" + sig + "/.socket.sock";
}

// Connects, sends one IPC command and reads until the JSON reply is balanced
// (Hyprland pretty-prints multi-line) or the connection ends / times out.
bool hypr_query(const std::string& path, const char* cmd, std::string& resp) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path.c_str());
    timeval tv{0, 200000};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return false;
    }
    if (::send(fd, cmd, std::strlen(cmd), 0) < 0) {
        ::close(fd);
        return false;
    }
    char buf[16384];
    int depth = 0;
    bool in_str = false, esc = false, done = false;
    while (!done) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break; // EOF, timeout or error: use what we have
        resp.append(buf, static_cast<size_t>(n));
        for (ssize_t i = 0; i < n; ++i) {
            const char c = buf[i];
            if (esc) { esc = false; continue; }
            if (c == '\\' && in_str) { esc = true; continue; }
            if (c == '"') { in_str = !in_str; continue; }
            if (in_str) continue;
            if (c == '{' || c == '[') ++depth;
            else if (c == '}' || c == ']') {
                if (--depth == 0) { done = true; break; }
            }
        }
        if (resp.size() > (4u << 20)) break; // runaway guard
    }
    ::close(fd);
    return !resp.empty();
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void poll_hyprland() {
    const std::string sock = hypr_socket_path();
    if (sock.empty()) {
        g_hypr.ok = false;
        g_hypr.have_mixxx = false;
        g_hypr.floating = false;
        return;
    }
    std::string resp;
    if (!hypr_query(sock, "j/activeworkspace", resp)) { g_hypr.ok = false; return; }
    GError* err = nullptr;
    JsonParser* parser = json_parser_new();
    if (!json_parser_load_from_data(parser, resp.c_str(), -1, &err)) {
        g_clear_error(&err);
        g_object_unref(parser);
        g_hypr.ok = false;
        return;
    }
    JsonNode* ws_node = json_parser_get_root(parser);
    g_hypr.active_ws = ws_node && JSON_NODE_HOLDS_OBJECT(ws_node)
                          ? static_cast<int>(json_object_get_int_member(json_node_get_object(ws_node), "id"))
                          : -1;
    g_object_unref(parser);

    resp.clear();
    if (!hypr_query(sock, "j/clients", resp)) { g_hypr.ok = false; return; }
    int cx = -1, cy = -1, cw = 0, chh = 0, cws = -1;
    bool found = false;
    bool floating = false;
    bool best_big = false;
    bool best_title = false;
    long long best_area = -1;
    parser = json_parser_new();
    if (json_parser_load_from_data(parser, resp.c_str(), -1, &err)) {
        JsonNode* root = json_parser_get_root(parser);
        if (JSON_NODE_HOLDS_ARRAY(root)) {
            JsonArray* arr = json_node_get_array(root);
            // Dialogs ("Allow Mixxx to hide the menu bar?", Preferences) share
            // the Mixxx class. Score every mapped candidate and keep the main
            // window: big enough, then largest area, then title == "Mixxx".
            for (guint i = 0; i < json_array_get_length(arr); ++i) {
                JsonObject* c = json_node_get_object(json_array_get_element(arr, i));
                if (c == nullptr) continue;
                if (!json_object_get_boolean_member(c, "mapped")) continue;
                if (json_object_has_member(c, "hidden") && json_object_get_boolean_member(c, "hidden"))
                    continue;
                const char* cls_s = json_object_has_member(c, "class")
                                        ? json_object_get_string_member(c, "class") : nullptr;
                const char* icls_s = json_object_has_member(c, "initialClass")
                                         ? json_object_get_string_member(c, "initialClass") : nullptr;
                const std::string cls = cls_s != nullptr ? lower(cls_s) : std::string();
                const std::string icls = icls_s != nullptr ? lower(icls_s) : std::string();
                if (cls.find("mixxx") == std::string::npos &&
                    icls.find("mixxx") == std::string::npos)
                    continue;
                JsonArray* at = json_object_get_array_member(c, "at");
                JsonArray* size = json_object_get_array_member(c, "size");
                JsonObject* ws = json_object_get_object_member(c, "workspace");
                if (at == nullptr || size == nullptr || ws == nullptr) continue;
                const int ncx = static_cast<int>(json_array_get_double_element(at, 0));
                const int ncy = static_cast<int>(json_array_get_double_element(at, 1));
                const int ncw = static_cast<int>(json_array_get_double_element(size, 0));
                const int nch = static_cast<int>(json_array_get_double_element(size, 1));
                const int ncws = json_object_get_int_member(ws, "id");
                const bool nfloat = json_object_has_member(c, "floating") &&
                                    json_object_get_boolean_member(c, "floating");
                const char* title = json_object_has_member(c, "title")
                                        ? json_object_get_string_member(c, "title") : nullptr;
                const bool title_mixxx = title != nullptr && std::strcmp(title, "Mixxx") == 0;
                const bool big = ncw >= 800 && nch >= 400;
                const long long area = static_cast<long long>(ncw) * static_cast<long long>(nch);
                const bool better = !found || (big && !best_big) ||
                                    (big == best_big && area > best_area) ||
                                    (big == best_big && area == best_area && title_mixxx && !best_title);
                if (!better) continue;
                cx = ncx;
                cy = ncy;
                cw = ncw;
                chh = nch;
                cws = ncws;
                floating = nfloat;
                best_big = big;
                best_title = title_mixxx;
                best_area = area;
                found = true;
            }
        }
    }
    g_clear_error(&err);
    g_object_unref(parser);
    g_hypr.have_mixxx = found;
    g_hypr.floating = floating;
    g_hypr.mixxx_ws = cws;
    if (!found) { g_hypr.ok = true; return; }

    resp.clear();
    if (!hypr_query(sock, "j/monitors", resp)) { g_hypr.ok = false; return; }
    double mon_x = 0, mon_y = 0, mon_w = 0, mon_h = 0, scale = 1.0;
    bool have_mon = false;
    parser = json_parser_new();
    if (json_parser_load_from_data(parser, resp.c_str(), -1, &err)) {
        JsonNode* root = json_parser_get_root(parser);
        if (JSON_NODE_HOLDS_ARRAY(root)) {
            JsonArray* arr = json_node_get_array(root);
            // j/monitors width/height are PHYSICAL px here; normalize to logical.
            for (guint i = 0; i < json_array_get_length(arr) && !have_mon; ++i) {
                JsonObject* m = json_node_get_object(json_array_get_element(arr, i));
                if (m == nullptr) continue;
                const double sc = json_object_has_member(m, "scale")
                                      ? json_object_get_double_member(m, "scale") : 1.0;
                const double mx = json_object_get_double_member(m, "x") / (sc > 0 ? sc : 1.0);
                const double my = json_object_get_double_member(m, "y") / (sc > 0 ? sc : 1.0);
                const double mw = json_object_get_double_member(m, "width") / (sc > 0 ? sc : 1.0);
                const double mh = json_object_get_double_member(m, "height") / (sc > 0 ? sc : 1.0);
                if (cx >= mx && cx < mx + mw && cy >= my && cy < my + mh) {
                    mon_x = mx; mon_y = my; mon_w = mw; mon_h = mh;
                    scale = sc > 0 ? sc : 1.0;
                    have_mon = true;
                }
            }
            if (!have_mon && json_array_get_length(arr) > 0) { // fallback: first monitor
                JsonObject* m = json_node_get_object(json_array_get_element(arr, 0));
                const double sc = json_object_get_double_member(m, "scale");
                mon_x = json_object_get_double_member(m, "x") / sc;
                mon_y = json_object_get_double_member(m, "y") / sc;
                mon_w = json_object_get_double_member(m, "width") / sc;
                mon_h = json_object_get_double_member(m, "height") / sc;
                scale = sc;
                have_mon = true;
            }
        }
    }
    g_clear_error(&err);
    g_object_unref(parser);

    g_hypr.scale = have_mon ? scale : 1.0;
    g_hypr.mon_x = have_mon ? mon_x : 0.0;
    g_hypr.mon_y = have_mon ? mon_y : 0.0;
    g_hypr.mon_w_log = have_mon ? static_cast<int>(mon_w) : 0;
    g_hypr.mon_h_log = have_mon ? static_cast<int>(mon_h) : 0;
    g_hypr.win_x = cx - mon_x; // j/clients at/size are logical px (see header)
    g_hypr.win_y = cy - mon_y;
    g_hypr.win_w = cw;
    g_hypr.win_h = chh;
    g_hypr.ok = true;
}

// ---------------------------------------------------------------------------
// Strict auto-hide
// ---------------------------------------------------------------------------
bool visible_now() {
    if (!g_hypr.ok || !g_hypr.have_mixxx) return false;              // (a)
    if (g_hypr.mixxx_ws != g_hypr.active_ws) return false;           // (b)
    if (now_ms() - g_last_udp_ms > kUdpTimeoutMs) return false;      // (c)
    return true;
}

// ---------------------------------------------------------------------------
// Non-blocking WaveformSplitter auto-alignment via grim (P6 PPM strip)
// ---------------------------------------------------------------------------
bool splitter_probe_disabled() {
    static const bool disabled = []() {
        const char* env = g_getenv("XBOX_DJ_HUD_NO_SPLITTER_PROBE");
        return env != nullptr && std::strcmp(env, "1") == 0;
    }();
    return disabled;
}

// Parses a binary P6 PPM strip (40x320 logical px at monitor `scale`) and
// locates Mixxx LateNight's centered 3-line gray WaveformSplitter grip (rows y,
// y+2, y+6). Returns true and sets `grip_y_out` in window-relative logical px.
bool detect_splitter_grip_ppm(const unsigned char* data, std::size_t len,
                              double scale, int y_origin_win_rel,
                              double& grip_y_out) {
    if (data == nullptr || len < 11 || !(scale > 0.0)) return false;

    std::size_t pos = 0;
    auto read_token = [&](std::string& tok) -> bool {
        tok.clear();
        while (pos < len) {
            const unsigned char c = data[pos];
            if (c == '#') {
                while (pos < len && data[pos] != '\n') ++pos;
                continue;
            }
            if (std::isspace(c)) {
                ++pos;
                continue;
            }
            break;
        }
        while (pos < len && !std::isspace(data[pos]) && data[pos] != '#') {
            tok.push_back(static_cast<char>(data[pos++]));
            if (tok.size() > 32) return false;
        }
        return !tok.empty();
    };

    std::string tok;
    if (!read_token(tok) || tok != "P6") return false;
    auto parse_pos_int = [&](int& out) -> bool {
        if (!read_token(tok)) return false;
        long val = 0;
        for (char c : tok) {
            if (!std::isdigit(static_cast<unsigned char>(c))) return false;
            val = val * 10 + (c - '0');
            if (val > 100000) return false;
        }
        if (val <= 0) return false;
        out = static_cast<int>(val);
        return true;
    };

    int width = 0, height = 0, maxval = 0;
    if (!parse_pos_int(width) || !parse_pos_int(height) || !parse_pos_int(maxval))
        return false;
    if (maxval != 255) return false;
    // P6 header ends with a single whitespace byte immediately before RGB data.
    if (pos >= len || !std::isspace(data[pos])) return false;
    ++pos;

    const std::size_t need = static_cast<std::size_t>(width) *
                             static_cast<std::size_t>(height) * 3u;
    if (len - pos < need) return false;
    const unsigned char* rgb = data + pos;

    const int max_y_rel = static_cast<int>(std::floor(height / scale)) - 8;
    if (max_y_rel < 0) return false;
    const int max_lx = std::min(38, static_cast<int>(std::floor((width - 1) / scale)));

    auto row_stats = [&](int ly, bool& neutral, double& avg) -> bool {
        const int py = static_cast<int>(std::llround(ly * scale));
        if (py < 0 || py >= height) return false;
        neutral = true;
        double sum = 0.0;
        int count = 0;
        const std::size_t row_off = static_cast<std::size_t>(py) *
                                    static_cast<std::size_t>(width) * 3u;
        for (int lx = 2; lx < max_lx; lx += 3) {
            const int px = static_cast<int>(std::llround(lx * scale));
            if (px < 0 || px >= width) continue;
            const std::size_t off = row_off + static_cast<std::size_t>(px) * 3u;
            const int r = rgb[off];
            const int g = rgb[off + 1];
            const int b = rgb[off + 2];
            if (std::abs(r - g) > 8 || std::abs(g - b) > 8) neutral = false;
            sum += (r + g + b) / 3.0;
            ++count;
        }
        if (count == 0) return false;
        avg = sum / count;
        return true;
    };

    for (int y_rel = 0; y_rel <= max_y_rel; ++y_rel) {
        bool n0 = false, n1 = false, n2 = false, n3 = false, n6 = false;
        double a0 = 0.0, a1 = 0.0, a2 = 0.0, a3 = 0.0, a6 = 0.0;
        if (!row_stats(y_rel, n0, a0) ||
            !row_stats(y_rel + 1, n1, a1) ||
            !row_stats(y_rel + 2, n2, a2) ||
            !row_stats(y_rel + 3, n3, a3) ||
            !row_stats(y_rel + 6, n6, a6)) {
            continue;
        }
        if (n0 && n2 && n6 &&
            (a0 >= 40.0 && a0 <= 145.0) &&
            (a2 >= 40.0 && a2 <= 145.0) &&
            (a6 >= 35.0 && a6 <= 145.0) &&
            (a1 < a0 - 15.0) && (a3 < a2 - 15.0)) {
            grip_y_out = static_cast<double>(y_origin_win_rel + y_rel);
            return true;
        }
    }
    return false;
}

bool g_probe_running = false;
bool g_probe_inited = false;
bool g_prev_use_4 = false;
double g_prev_win_w = 0.0;
double g_prev_win_h = 0.0;
unsigned long long g_last_probe_ms = 0;
guint g_probe_delay_id = 0;

struct ProbeCtx {
    bool use_4 = false;
    double win_w = 0.0;
    double win_h = 0.0;
    double scale = 1.0;
    int y_origin_win_rel = 90;
};

void on_splitter_probe_done(GObject* source, GAsyncResult* res, gpointer user_data) {
    std::unique_ptr<ProbeCtx> ctx(static_cast<ProbeCtx*>(user_data));
    g_probe_running = false;
    GSubprocess* proc = G_SUBPROCESS(source);
    GBytes* out = nullptr;
    GError* err = nullptr;
    const gboolean ok = g_subprocess_communicate_finish(proc, res, &out, nullptr, &err);
    if (!ok) {
        if (dbg() && err != nullptr)
            g_printerr("xbox-dj-hud: splitter grim finish: %s\n", err->message);
        g_clear_error(&err);
        if (out != nullptr) g_bytes_unref(out);
        return;
    }
    if (out == nullptr) return;
    if (!g_subprocess_get_successful(proc)) {
        g_bytes_unref(out);
        return;
    }
    gsize len = 0;
    const auto* data = static_cast<const unsigned char*>(g_bytes_get_data(out, &len));
    double grip_y = 0.0;
    const bool found = data != nullptr &&
                       detect_splitter_grip_ppm(data, static_cast<std::size_t>(len),
                                                ctx->scale, ctx->y_origin_win_rel, grip_y);
    g_bytes_unref(out);
    if (!found) {
        if (dbg()) g_print("xbox-dj-hud: splitter grip not found (use4=%d)\n", ctx->use_4 ? 1 : 0);
        return;
    }
    // Discard stale probe if mode or window size changed while grim ran.
    if (ctx->use_4 != using_4deck_layout() ||
        std::fabs(ctx->win_w - g_hypr.win_w) > 0.5 ||
        std::fabs(ctx->win_h - g_hypr.win_h) > 0.5) {
        return;
    }
    const double base_y_adj = g_window_ay * (ctx->win_h - g_window_ref_h) +
                              (g_hide_menubar ? 0.0 : g_menubar_dy);
    const double expected_grip_y = (ctx->use_4 ? 196.0 : 140.0) + base_y_adj;
    const double next_dy = std::clamp(grip_y - expected_grip_y, -120.0, 180.0);
    if (std::fabs(next_dy - g_splitter_dy) >= 0.5) {
        g_splitter_dy = next_dy;
        if (dbg())
            g_print("xbox-dj-hud: splitter lock use4=%d grip_y=%.1f expected=%.1f dy=%.1f\n",
                    ctx->use_4 ? 1 : 0, grip_y, expected_grip_y, next_dy);
        if (g_area != nullptr) gtk_widget_queue_draw(g_area);
    }
}

void trigger_splitter_probe() {
    if (splitter_probe_disabled() || g_probe_running || !visible_now()) return;
    if (g_hypr.win_w < 40.0 || g_hypr.win_h < 200.0 || !(g_hypr.scale > 0.0)) return;

    const long raw_gx = std::lround(g_hypr.mon_x + g_hypr.win_x + g_hypr.win_w * 0.5 - 20.0);
    const long raw_gy = std::lround(g_hypr.mon_y + g_hypr.win_y + 90.0);
    const long gx = std::max(0L, raw_gx);
    const long gy = std::max(0L, raw_gy);
    const int y_origin_win_rel = static_cast<int>(90L + (gy - raw_gy));

    char geom[64];
    std::snprintf(geom, sizeof(geom), "%ld,%ld 40x320", gx, gy);

    GError* err = nullptr;
    GSubprocess* proc = g_subprocess_new(
        static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE),
        &err, "grim", "-g", geom, "-t", "ppm", "-", nullptr);
    if (proc == nullptr) {
        if (dbg() && err != nullptr)
            g_printerr("xbox-dj-hud: splitter grim spawn: %s\n", err->message);
        g_clear_error(&err);
        return;
    }
    g_probe_running = true;
    g_last_probe_ms = now_ms();
    auto* ctx = new ProbeCtx{using_4deck_layout(), g_hypr.win_w, g_hypr.win_h,
                             g_hypr.scale, y_origin_win_rel};
    g_subprocess_communicate_async(proc, nullptr, nullptr, on_splitter_probe_done, ctx);
    g_object_unref(proc);
}

gboolean on_delayed_splitter_probe(gpointer) {
    g_probe_delay_id = 0;
    if (visible_now()) trigger_splitter_probe();
    return G_SOURCE_REMOVE;
}

void schedule_delayed_splitter_probe() {
    if (g_probe_delay_id != 0) {
        g_source_remove(g_probe_delay_id);
        g_probe_delay_id = 0;
    }
    g_probe_delay_id = g_timeout_add(220, on_delayed_splitter_probe, nullptr);
}

void cancel_delayed_splitter_probe() {
    if (g_probe_delay_id != 0) {
        g_source_remove(g_probe_delay_id);
        g_probe_delay_id = 0;
    }
}

void sync_splitter_probe(bool vis) {
    if (!vis) {
        cancel_delayed_splitter_probe();
        return;
    }
    const bool use_4 = using_4deck_layout();
    const bool just_shown = !g_probe_inited || !g_was_visible;
    const bool mode_changed = g_probe_inited && (use_4 != g_prev_use_4);
    const bool size_changed = g_probe_inited &&
                              (std::fabs(g_hypr.win_w - g_prev_win_w) > 0.5 ||
                               std::fabs(g_hypr.win_h - g_prev_win_h) > 0.5);
    g_probe_inited = true;
    g_prev_use_4 = use_4;
    g_prev_win_w = g_hypr.win_w;
    g_prev_win_h = g_hypr.win_h;

    if (mode_changed) {
        g_splitter_dy = 0.0;
        trigger_splitter_probe();
        schedule_delayed_splitter_probe();
        return;
    }
    if (just_shown || size_changed) {
        trigger_splitter_probe();
        if (size_changed) schedule_delayed_splitter_probe();
        return;
    }
    if (!g_probe_running && now_ms() - g_last_probe_ms >= kSplitterProbeMs) {
        trigger_splitter_probe();
    }
}

// ---------------------------------------------------------------------------
// Cairo painting
// ---------------------------------------------------------------------------
void rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    r = std::min(r, std::min(w, h) / 2.0);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

// Soft outer glow (three widening, fading strokes) + crisp border.
void draw_highlight(cairo_t* cr, double x, double y, double w, double h, Rgb c,
                    double border_w) {
    static const double kGlowW[3] = {16.0, 10.0, 5.0};
    static const double kGlowA[3] = {0.05, 0.10, 0.18};
    const double r = std::min(10.0, std::min(w, h) / 2.0);
    for (int i = 0; i < 3; ++i) {
        cairo_set_line_width(cr, kGlowW[i]);
        cairo_set_source_rgba(cr, c.r, c.g, c.b, kGlowA[i]);
        rounded_rect(cr, x, y, w, h, r);
        cairo_stroke(cr);
    }
    cairo_set_line_width(cr, border_w);
    cairo_set_source_rgba(cr, c.r, c.g, c.b, 1.0);
    rounded_rect(cr, x, y, w, h, r);
    cairo_stroke(cr);
}

std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

// Dark translucent floating tag: label (+ mini level bar on knobs), hotcue /
// button hints, or the loop-size mode. Docked above the box, below near top.
void draw_tag(cairo_t* cr, const HudState& s, double bx, double by, double bw,
              double bh, Rgb col, const char* prefix = nullptr) {
    std::string text;
    bool bar = false;
    if (s.x_loop) {
        text = "X: Loop Size";
    } else if (s.id.size() >= 7 && s.id.compare(s.id.size() - 5, 5, "_RATE") == 0) {
        text = upper(s.label) + " (REL)  R3: Reset";
    } else if (s.kind == "knob") {
        text = upper(s.label) + " " + std::to_string(s.pct) + "%";
        bar = true;
    } else if (s.id.size() >= 6 && s.id.compare(s.id.size() - 4, 4, "_CUE") == 0) {
        text = "A: Cue  |  Hold A + B/M2: Cue->Play";
    } else if (s.id.find("_HC") != std::string::npos) {
        text = "A: Press  R3: Clear";
    } else {
        text = "A: Press";
    }
    if (prefix != nullptr && *prefix != '\0') {
        text = std::string(prefix) + text;
    }

    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string("Sans Bold 10");
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_text(layout, text.c_str(), -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);

    const double pad_x = 9.0, pad_y = 5.0, bar_gap = 3.0, bar_h = 4.0;
    const double bar_w = std::max(static_cast<double>(tw), 56.0);
    const double tag_w = std::max(static_cast<double>(tw), bar_w) + 2 * pad_x;
    const double tag_h = th + (bar ? bar_gap + bar_h : 0.0) + 2 * pad_y;

    double tx = bx + bw / 2.0 - tag_w / 2.0;
    if (g_hypr.mon_w_log > 0)
        tx = std::clamp(tx, 3.0, g_hypr.mon_w_log - tag_w - 3.0);
    double ty = by - tag_h - 7.0;
    if (ty < 2.0) ty = by + bh + 7.0; // near the top edge: dock below

    rounded_rect(cr, tx, ty, tag_w, tag_h, 6.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.90);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.96, 0.96, 0.97);
    cairo_move_to(cr, tx + pad_x, ty + pad_y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);

    if (bar) {
        const double byy = ty + pad_y + th + bar_gap;
        rounded_rect(cr, tx + pad_x, byy, bar_w, bar_h, 2.0);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.20);
        cairo_fill(cr);
        const double frac = std::clamp(s.pct / 100.0, 0.0, 1.0);
        if (frac > 0.0) {
            rounded_rect(cr, tx + pad_x, byy, bar_w * frac, bar_h, 2.0);
            cairo_set_source_rgba(cr, col.r, col.g, col.b, 1.0);
            cairo_fill(cr);
        }
    }
}

// Centered dark pill with a colored stroke. `x`/`w` are the centering span.
void draw_banner(cairo_t* cr, double x, double y, double w, const char* text, Rgb col) {
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string("Sans Bold 11");
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_text(layout, text, -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);
    const double pad_x = 10.0, pad_y = 4.0;
    const double pw = static_cast<double>(tw) + 2 * pad_x;
    const double ph = static_cast<double>(th) + 2 * pad_y;
    double px = x + (w - pw) / 2.0;
    if (g_hypr.mon_w_log > 0)
        px = std::clamp(px, 3.0, std::max(3.0, g_hypr.mon_w_log - pw - 3.0));
    rounded_rect(cr, px, y, pw, ph, ph / 2.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.92);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.5);
    cairo_set_source_rgba(cr, col.r, col.g, col.b, 0.95);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.96, 0.96, 0.97);
    cairo_move_to(cr, px + pad_x, y + pad_y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

double hud_y_offset() {
    static const double off = []() {
        const char* env = g_getenv("XBOX_DJ_HUD_Y_OFFSET");
        return (env != nullptr && *env != '\0') ? g_ascii_strtod(env, nullptr) : 0.0;
    }();
    return off;
}

// Box top-left for a layout entry, in Cairo (logical) coordinates.
void box_pos(const CtrlBox& b, double& x, double& y) {
    const double eff_w = std::max(g_hypr.win_w, 1280.0);
    x = g_hypr.win_x + b.ax * eff_w + b.dx;
    y = g_hypr.win_y + b.dy + g_window_ay * (g_hypr.win_h - g_window_ref_h) +
        (g_hide_menubar ? 0.0 : g_menubar_dy) + g_splitter_dy + hud_y_offset();
}

// Center `text` in the box (x, y, w, h). Pango alignment owns the horizontal
// center; the origin is the box's left edge.
void paint_centered(cairo_t* cr, const char* font, const char* text,
                    double x, double y, double w, double h,
                    double r, double g, double b, double a) {
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string(font);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    pango_layout_set_width(layout, static_cast<int>(std::max(1.0, w) * PANGO_SCALE));
    pango_layout_set_text(layout, text, -1);
    int th = 0;
    pango_layout_get_pixel_size(layout, nullptr, &th);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, x, y + std::max(0.0, (h - th) / 2.0));
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

// Deck-picker card centered on the tracks pane. Supports both 1P (D1/D2) and
// 2P same-side deck pairs (P1: D3/D1, P2: D2/D4).
void draw_deck_picker(cairo_t* cr, double pane_x, double pane_y, double pane_w, double pane_h,
                      int lib_deck, int left_deck, int right_deck, const char* owner_tag = nullptr) {
    double cw = 420.0;
    double ch = 112.0;
    if (pane_w < cw) cw = std::max(80.0, pane_w);
    if (pane_h < ch) ch = std::max(48.0, pane_h);
    double mx = pane_x + (pane_w - cw) / 2.0;
    double my = pane_y + (pane_h - ch) / 2.0;
    if (g_hypr.mon_w_log > 0) {
        mx = std::clamp(mx, 3.0, std::max(3.0, g_hypr.mon_w_log - cw - 3.0));
        my = std::clamp(my, 3.0, std::max(3.0, g_hypr.mon_h_log - ch - 3.0));
    }
    const bool left_on = lib_deck == left_deck;
    const bool right_on = lib_deck == right_deck;
    const Rgb stroke = left_on ? deck_color(left_deck) : right_on ? deck_color(right_deck) : kPurple;

    rounded_rect(cr, mx, my, cw, ch, 12.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.94);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 2.0);
    cairo_set_source_rgba(cr, stroke.r, stroke.g, stroke.b, 0.95);
    cairo_stroke(cr);

    std::string heading = owner_tag ? (std::string(owner_tag) + " LOAD SELECTED SONG TO:")
                                    : std::string("LOAD SELECTED SONG TO:");
    paint_centered(cr, "Sans Bold 11", heading.c_str(),
                   mx, my + 6.0, cw, 18.0, 0.96, 0.96, 0.97, 1.0);

    const double pill_h = std::min(36.0, std::max(18.0, ch - 62.0));
    const double pill_w = std::min(170.0, std::max(40.0, (cw - 36.0) / 2.0));
    const double gap = 16.0;
    const double row_w = pill_w * 2.0 + gap;
    const double px0 = mx + (cw - row_w) / 2.0;
    const double py = my + 28.0;
    auto pill = [&](double px, const char* label, bool on, Rgb col) {
        rounded_rect(cr, px, py, pill_w, pill_h, pill_h / 2.0);
        if (on) {
            cairo_set_source_rgba(cr, col.r, col.g, col.b, 0.32);
            cairo_fill_preserve(cr);
            cairo_set_line_width(cr, 2.0);
            cairo_set_source_rgba(cr, col.r, col.g, col.b, 1.0);
            cairo_stroke(cr);
            paint_centered(cr, "Sans Bold 12", label, px, py, pill_w, pill_h,
                           col.r, col.g, col.b, 1.0);
        } else {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.05);
            cairo_fill_preserve(cr);
            cairo_set_line_width(cr, 1.0);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.28);
            cairo_stroke(cr);
            paint_centered(cr, "Sans Bold 12", label, px, py, pill_w, pill_h,
                           0.75, 0.75, 0.78, 0.55);
        }
    };
    const std::string l_lbl = "DECK " + std::to_string(left_deck);
    const std::string r_lbl = "DECK " + std::to_string(right_deck);
    pill(px0, l_lbl.c_str(), left_on, deck_color(left_deck));
    pill(px0 + pill_w + gap, r_lbl.c_str(), right_on, deck_color(right_deck));

    paint_centered(cr, "Sans 9",
                   "Left Stick / LB / RB: Pick Deck  |  A: Load  |  B: Back",
                   mx + 8.0, my + ch - 24.0, cw - 16.0, 16.0, 0.82, 0.84, 0.88, 1.0);
}

// 4-deck picker card centered on the tracks pane for 1P 4-Deck mode.
void draw_deck_picker_4deck(cairo_t* cr, double pane_x, double pane_y, double pane_w, double pane_h,
                            int lib_deck) {
    double cw = 520.0;
    double ch = 112.0;
    if (pane_w < cw) cw = std::max(120.0, pane_w);
    if (pane_h < ch) ch = std::max(48.0, pane_h);
    double mx = pane_x + (pane_w - cw) / 2.0;
    double my = pane_y + (pane_h - ch) / 2.0;
    if (g_hypr.mon_w_log > 0) {
        mx = std::clamp(mx, 3.0, std::max(3.0, g_hypr.mon_w_log - cw - 3.0));
        my = std::clamp(my, 3.0, std::max(3.0, g_hypr.mon_h_log - ch - 3.0));
    }
    const Rgb stroke = deck_color(lib_deck);

    rounded_rect(cr, mx, my, cw, ch, 12.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.94);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 2.0);
    cairo_set_source_rgba(cr, stroke.r, stroke.g, stroke.b, 0.95);
    cairo_stroke(cr);

    paint_centered(cr, "Sans Bold 11", "LOAD SELECTED SONG TO:",
                   mx, my + 6.0, cw, 18.0, 0.96, 0.96, 0.97, 1.0);

    static const int kOrder[4] = {3, 1, 2, 4};
    const double gap = 10.0;
    const double pill_h = std::min(36.0, std::max(18.0, ch - 62.0));
    const double pill_w = std::min(112.0, std::max(28.0, (cw - 32.0 - gap * 3.0) / 4.0));
    const double row_w = pill_w * 4.0 + gap * 3.0;
    const double px0 = mx + (cw - row_w) / 2.0;
    const double py = my + 28.0;
    for (int i = 0; i < 4; ++i) {
        const int d = kOrder[i];
        const bool on = (lib_deck == d);
        const Rgb col = deck_color(d);
        const double px = px0 + i * (pill_w + gap);
        const std::string lbl = "DECK " + std::to_string(d);
        rounded_rect(cr, px, py, pill_w, pill_h, pill_h / 2.0);
        if (on) {
            cairo_set_source_rgba(cr, col.r, col.g, col.b, 0.32);
            cairo_fill_preserve(cr);
            cairo_set_line_width(cr, 2.0);
            cairo_set_source_rgba(cr, col.r, col.g, col.b, 1.0);
            cairo_stroke(cr);
            paint_centered(cr, "Sans Bold 12", lbl.c_str(), px, py, pill_w, pill_h,
                           col.r, col.g, col.b, 1.0);
        } else {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.05);
            cairo_fill_preserve(cr);
            cairo_set_line_width(cr, 1.0);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.28);
            cairo_stroke(cr);
            paint_centered(cr, "Sans Bold 12", lbl.c_str(), px, py, pill_w, pill_h,
                           0.75, 0.75, 0.78, 0.55);
        }
    }

    paint_centered(cr, "Sans 9",
                   "Left Stick / LB / RB: Pick Deck  |  A: Load  |  B: Back",
                   mx + 8.0, my + ch - 24.0, cw - 16.0, 16.0, 0.82, 0.84, 0.88, 1.0);
}

// Draw one player's focus box + RESET gold flash + floating tag.
void draw_player_focus(cairo_t* cr, const HudState& s, Rgb base_col, const char* tag_prefix) {
    const CtrlBox* box = find_box(s.id);
    if (box == nullptr) return;
    Rgb col = base_col;
    if (s.flash == "A" || s.flash == "B" || s.flash == "Y") col = kGreen;
    const bool clr = s.event.rfind("CLR HC", 0) == 0;
    const bool rst = s.event.rfind("RESET D", 0) == 0;
    if (clr) col = kRed;
    if (rst) col = kGold;

    double bx = 0, by = 0;
    box_pos(*box, bx, by);
    draw_highlight(cr, bx, by, box->w, box->h, col, kBorderPx);

    // RESET D1..D4: EQ, filter, volume, and sync light up gold. Gain & Rate stay dark.
    if (rst && s.event.size() >= 8) {
        const char dch = s.event[7];
        static const char* kSuffixes[6] = {
            "_EQ_HIGH", "_EQ_MID", "_EQ_LOW", "_FILTER", "_VOL", "_SYNC"
        };
        for (const char* suf : kSuffixes) {
            const std::string kid = std::string("D") + dch + suf;
            const CtrlBox* kb = find_box(kid);
            if (kb == nullptr) continue;
            double kx = 0, ky = 0;
            box_pos(*kb, kx, ky);
            draw_highlight(cr, kx, ky, kb->w, kb->h, kGold, 2.0);
        }
    }

    draw_tag(cr, s, bx, by, box->w, box->h, col, tag_prefix);
}

// Library border over the sidebar or tracks pane, the deck-picker card,
// scratch jog rings, and the bumper-override / vol-swap pills.
void draw_mode_overlays(cairo_t* cr, const HudState& s, const char* owner_tag, double banner_y_off) {
    const bool is_4deck = using_4deck_layout();
    const double y_adj = g_window_ay * (g_hypr.win_h - g_window_ref_h) +
                         (g_hide_menubar ? 0.0 : g_menubar_dy) + g_splitter_dy + hud_y_offset();
    if (s.lib_stage == 1 || s.lib_stage == 2 || s.lib_stage == 3) {
        const double side_w = std::min(268.0, g_hypr.win_w * 0.22);
        const double y = g_hypr.win_y + (is_4deck ? 683.0 : 412.0) + y_adj;
        double x = g_hypr.win_x + 6.0;
        double w = side_w;
        if (s.lib_stage != 1) {
            x = g_hypr.win_x + side_w + 8.0;
            w = g_hypr.win_w - (x - g_hypr.win_x) - 6.0;
        }
        const double h = g_hypr.win_h - (y - g_hypr.win_y) - 6.0;
        if (w > 8.0 && h > 8.0) {
            draw_highlight(cr, x, y, w, h, kPurple, kBorderPx);
            const std::string pfx = owner_tag ? (std::string(owner_tag) + " ") : std::string();
            if (s.lib_stage == 1) {
                const std::string t = pfx + "LIBRARY: SIDEBAR  |  Stick: Browse / R: Expand  |  A: Open Tracks  |  B: Exit";
                draw_banner(cr, x, y + 8.0, w, t.c_str(), kPurple);
            } else if (s.lib_stage == 2) {
                const std::string t = pfx + "LIBRARY: TRACKS  |  Stick: Pick Song  |  A: Choose Deck  |  B: Sidebar";
                draw_banner(cr, x, y + 8.0, w, t.c_str(), kPurple);
            } else if (s.four_deck && !g_two_player) {
                draw_deck_picker_4deck(cr, x, y, w, h, s.lib_deck);
            } else {
                draw_deck_picker(cr, x, y, w, h, s.lib_deck, s.lb_deck, s.rb_deck, owner_tag);
            }
        }
    }
    auto jog = [&](int deck, Rgb col) {
        const std::string jid = "D" + std::to_string(deck) + "_JOG";
        const CtrlBox* jb = find_box(jid);
        if (jb == nullptr) return;
        double jx = 0, jy = 0;
        box_pos(*jb, jx, jy);
        draw_highlight(cr, jx, jy, jb->w, jb->h, col, kBorderPx);
        const std::string lbl = "SCRATCH D" + std::to_string(deck);
        draw_banner(cr, jx - 24.0, jy - 30.0, jb->w + 48.0, lbl.c_str(), col);
    };
    if (s.scratch >= 1 && s.scratch <= 4) {
        jog(s.scratch, deck_color(s.scratch));
    }
    const bool dual_active = s.vol_swap || s.dual_cc != 0;
    if (s.ovr_deck >= 1 && s.ovr_deck <= 4 && !dual_active) {
        const char* side_btn = (s.ovr_deck == s.lb_deck) ? "LB" : "RB";
        const std::string pfx = owner_tag ? (std::string(owner_tag) + " ") : std::string();
        const std::string text = pfx + side_btn + ": DECK " + std::to_string(s.ovr_deck) +
            "   Spin Stick: Scratch (CCW Fwd / CW Rew)  A: Cue (+B/M2 Play)"
            "  B: Loop  Y: Sync  M2: Play  M1: PFL  Up/Dn/Bk/St: HC1-4";
        draw_banner(cr, g_hypr.win_x, g_hypr.win_y + 8.0 + banner_y_off, g_hypr.win_w, text.c_str(), kGold);
    }
    if (dual_active) {
        const int cc = s.dual_cc != 0 ? s.dual_cc : 7;
        const char* suffix = "_VOL";
        const char* title = "VOL SWAP";
        const char* hint = "Swap Faders";
        if (cc == 2) {
            suffix = "_EQ_HIGH";
            title = "HI EQ SWAP";
            hint = "Swap Hi EQ";
        } else if (cc == 3) {
            suffix = "_EQ_MID";
            title = "MID EQ SWAP";
            hint = "Swap Mid EQ";
        } else if (cc == 4) {
            suffix = "_EQ_LOW";
            title = "LO EQ SWAP";
            hint = "Swap Lo EQ";
        }
        auto hl = [&](int deck, Rgb col) {
            const std::string vid = "D" + std::to_string(deck) + suffix;
            const CtrlBox* kb = find_box(vid);
            if (kb == nullptr) return;
            double kx = 0, ky = 0;
            box_pos(*kb, kx, ky);
            draw_highlight(cr, kx, ky, kb->w, kb->h, col, kBorderPx);
        };
        const int ld = s.dual_l_deck;
        const int rd = s.dual_r_deck;
        hl(ld, deck_color(ld));
        hl(rd, deck_color(rd));
        const int lv = (s.dual_cc != 0) ? s.dual_left : s.lb_vol;
        const int rv = (s.dual_cc != 0) ? s.dual_right : s.rb_vol;
        char text[192];
        const std::string pfx = owner_tag ? (std::string(owner_tag) + " ") : std::string();
        const char* swap_stick = (s.four_deck && ((ld == 2 && rd == 4) ||
                                                  (ld == 3 && rd == 2) ||
                                                  (ld == 1 && rd == 4)))
                                     ? "LStick"
                                     : "RStick";
        std::snprintf(text, sizeof(text),
                      "%s%s  D%d %d%% <-> D%d %d%%   |   %s: %s   |   R3: Deck Reset (keeps Gain & Rate)",
                      pfx.c_str(), title, ld, lv, rd, rv, swap_stick, hint);
        draw_banner(cr, g_hypr.win_x, g_hypr.win_y + 8.0 + banner_y_off, g_hypr.win_w, text, kGold);
    }
    if (s.event == "LIB BUSY") {
        const std::string pfx = owner_tag ? (std::string(owner_tag) + " ") : std::string();
        const std::string text = pfx + "LIBRARY BUSY (other player browsing)";
        draw_banner(cr, g_hypr.win_x, g_hypr.win_y + 8.0 + banner_y_off, g_hypr.win_w, text.c_str(), kPurple);
    }
}

// Two-row combo bar docked on the bottom edge of the Mixxx window.
// Hidden with the HUD (caller already returned) and by XBOX_DJ_HUD_NO_CHEAT=1.
void draw_cheat_sheet(cairo_t* cr, const HudState&) {
    const char* off = std::getenv("XBOX_DJ_HUD_NO_CHEAT");
    if (off != nullptr && std::strcmp(off, "1") == 0) return;
    if (g_hypr.win_w < 64.0 || g_hypr.win_h < 48.0) return;

    const char* text = g_two_player
        ? "2P B2B  |  P1 Left: LB=D3  RB=D1  |  P2 Right: LB=D2  RB=D4  |  DropCut: X+B(Play)/X+A(HC1)  SoloCut: X+Y  EqDrop: X+M2  |  Vol/EQ Swap: LB+RB+RStick\n"
          "DECK    |  Loop: B  Size: Hold X+LStick  |  SyncAll: LB+RB+Y  |  Reset(no Gain/Rate, SyncOff): LB+RB+R3  |  HC1-8: A=Hit R3=Clr  |  Scratch: Hold LB/RB + Spin\n"
          "JUMPS   |  M1: Vol  M2: Play  L3: HC1  Back: Filter  |  Start: Shared Library  |  LT/RT: Shared Crossfader"
        : g_state.four_deck
        ? "4-DECK  |  LB/RB: Go/Flip Side  |  Same: LB+RStick(D3<->D1) RB+LStick(D2<->D4)  |  Cross: LB+RB+RStick(D1<->D2/D3<->D4) +LStick(D3<->D2/D1<->D4)\n"
          "DECK    |  Loop: B  Size: Hold X+LStick  DropCut: X+B/X+A  SoloCut: X+Y  EqDrop: X+M2  |  SyncAll: LB+RB+Y  |  Scratch: Hold LB+LStick / RB+RStick  |  Reset: LB+RB+R3  |  HC1-8: A=Hit R3=Clr\n"
          "JUMPS   |  M1: Vol  M2: Play  L3: HC1  Back: Filter  |  Start: 4-Deck Lib (Stick/LB/RB + A Load + B Back)  |  LT/RT: Crossfader"
        : "COMBOS  |  Cue->Play: Hold A(Cue)+B/M2  |  DropCut: X+B(Play)/X+A(HC1)  SoloCut: X+Y  EqDrop: X+M2  |  Scratch: Hold LB/RB + Spin Stick  |  Vol/EQ Swap: LB+RB+RStick\n"
          "DECK    |  Loop: B  Size: Hold X+LStick  |  SyncAll: LB+RB+Y  |  Reset(no Gain/Rate, SyncOff): LB+RB+R3  |  HC1-8: A=Hit R3=Clr  |  Off-Deck: Hold LB/RB + A/B/Y/M1/M2\n"
          "JUMPS   |  M1: Vol  M2: Play  L3: HC1  Back: Filter  |  Start: Lib (Stick + A Enter/Load + B Back)  |  LB/RB(tap): Mirror";

    const double avail = std::max(40.0, g_hypr.win_w - 16.0);
    PangoLayout* layout = pango_cairo_create_layout(cr);
    PangoFontDescription* desc = pango_font_description_from_string("Sans 8.5");
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    pango_layout_set_width(layout, static_cast<int>(avail * PANGO_SCALE));
    pango_layout_set_text(layout, text, -1);
    int tw = 0, th = 0;
    pango_layout_get_pixel_size(layout, &tw, &th);

    const double pad_x = 12.0, pad_y = 5.0;
    const double pw = std::min(avail, static_cast<double>(tw) + 2 * pad_x);
    const double ph = static_cast<double>(th) + 2 * pad_y;
    const double span_x = g_hypr.win_x + 8.0;
    double px = span_x + (avail - pw) / 2.0;
    const double py = g_hypr.win_y + g_hypr.win_h - ph - 8.0;

    rounded_rect(cr, px, py, pw, ph, 8.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.86);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
    cairo_stroke(cr);
    cairo_set_source_rgb(cr, 0.96, 0.96, 0.97);
    // PANGO_ALIGN_CENTER already centers glyphs inside [origin, origin + avail].
    // The pill shares that span, so the origin is span_x. Adding (pw - tw) / 2
    // would shift the line right a second time.
    cairo_move_to(cr, span_x, py + pad_y);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

void on_draw(GtkDrawingArea*, cairo_t* cr, int, int, gpointer) {
    if (!visible_now()) return; // fully transparent canvas (auto-hide)
    const HudState& s = g_state;
    if (dbg()) {
        static int n = 0;
        if ((n++ & 31) == 0)
            g_print("hud: +%llu draw #%d mode=%s id=%s\n",
                    now_ms(), n, g_two_player ? "2p" : (s.four_deck ? "4d" : "1p"), s.id.c_str());
    }
    if (!g_two_player) {
        draw_player_focus(cr, s, deck_color(s.deck), nullptr);
        draw_mode_overlays(cr, s, nullptr, 0.0);
    } else {
        const std::string p1_pfx = "P1·D" + std::to_string(s.deck) + " ";
        const std::string p2_pfx = "P2·D" + std::to_string(g_state2.deck) + " ";
        draw_player_focus(cr, s, kCyan, p1_pfx.c_str());
        if (g_state2.connected || !g_state2.id.empty()) {
            draw_player_focus(cr, g_state2, kOrange, p2_pfx.c_str());
        }
        draw_mode_overlays(cr, s, "P1", 0.0);
        const bool p1_banner = (s.ovr_deck >= 1 && s.ovr_deck <= 4) || s.vol_swap || s.dual_cc != 0 || s.event == "LIB BUSY";
        draw_mode_overlays(cr, g_state2, "P2", p1_banner ? 30.0 : 0.0);
    }
    draw_cheat_sheet(cr, s);
}

// ---------------------------------------------------------------------------
// Window construction
// ---------------------------------------------------------------------------
void apply_click_through(GtkWidget* win, gpointer) {
    GdkSurface* surf = gtk_native_get_surface(GTK_NATIVE(win));
    if (surf == nullptr) return;
    if (dbg()) g_print("hud: surface %p realized/mapped\n", (void*)surf);
    // Empty input region => every pointer event falls through to Mixxx.
    // GDK takes ownership of the region; do not destroy it here.
    gdk_surface_set_input_region(surf, cairo_region_create());
}

const char* kCss = "window { background: transparent; }\n";

void on_activate(GtkApplication* app, gpointer) {
    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, kCss);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                               GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget* win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(win), "xbox-dj-hud");
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);

    // Full-monitor overlay: anchor all four edges, no margins, no exclusive
    // zone, so Cairo (0,0) == monitor (0,0).
    gtk_layer_init_for_window(GTK_WINDOW(win));
    gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, 0);
    gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
    gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_LEFT, 0);
    gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, 0);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(win), -1);

    g_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(g_area, TRUE);
    gtk_widget_set_vexpand(g_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(g_area), on_draw, nullptr, nullptr);
    gtk_window_set_child(GTK_WINDOW(win), g_area);

    g_signal_connect(win, "realize", G_CALLBACK(apply_click_through), nullptr);
    g_signal_connect(win, "map", G_CALLBACK(apply_click_through), nullptr);

    check_layout();
    check_mixxx_cfg();
    gtk_window_present(GTK_WINDOW(win));
}

// ---------------------------------------------------------------------------
// Main loop
// ---------------------------------------------------------------------------
gboolean on_tick(gpointer) {
    check_layout();
    check_mixxx_cfg();
    poll_hyprland();
    const bool vis = visible_now();
    sync_splitter_probe(vis);
    if (vis != g_was_visible) {
        g_was_visible = vis;
        if (dbg() && g_area != nullptr)
            g_print("hud: vis=%d alloc=%dx%d\n", vis,
                    gtk_widget_get_width(g_area),
                    gtk_widget_get_height(g_area));
        if (dbg()) g_print("xbox-dj-hud: +%llu %s\n", now_ms(), vis ? "VISIBLE" : "hidden");
        if (g_area != nullptr) gtk_widget_queue_draw(g_area);
    }
    if (vis && g_area != nullptr) gtk_widget_queue_draw(g_area); // live level bar
    return G_SOURCE_CONTINUE;
}

gboolean on_udp(GIOChannel* src, GIOCondition, gpointer) {
    const gint fd = g_io_channel_unix_get_fd(src);
    char buf[4096];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break; // EAGAIN or closed: keep watching
        buf[n] = '\0';
        parse_state(buf);
        g_last_udp_ms = now_ms();
        if (visible_now() && g_probe_inited && using_4deck_layout() != g_prev_use_4)
            sync_splitter_probe(true);
        if (dbg()) g_print("hud: +%llu udp id='%s'\n", g_last_udp_ms, g_state.id.c_str());
        if (g_area != nullptr) gtk_widget_queue_draw(g_area);
    }
    return G_SOURCE_CONTINUE;
}

gboolean on_signal(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_CONTINUE;
}

int udp_socket() {
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(kHudPort));
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

} // namespace

int main(int argc, char** argv) {
    const int fd = udp_socket();
    if (fd < 0) {
        std::fprintf(stderr, "xbox-dj-hud: cannot bind UDP 127.0.0.1:%d\n", kHudPort);
        return 1;
    }
    // g_io_add_watch (not g_unix_fd_add): the callback receives the channel,
    // from which we recover the fd.
    GIOChannel* udp_chan = g_io_channel_unix_new(fd);
    g_io_add_watch(udp_chan, G_IO_IN, on_udp, nullptr);

    GtkApplication* app = gtk_application_new("org.xboxdj.hud", G_APPLICATION_NON_UNIQUE);
    g_unix_signal_add(SIGINT, on_signal, app);
    g_unix_signal_add(SIGTERM, on_signal, app);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), nullptr);
    g_timeout_add(kPollMs, on_tick, nullptr);

    const int rc = g_application_run(G_APPLICATION(app), argc, argv);
    cancel_delayed_splitter_probe();
    g_object_unref(app);
    g_io_channel_shutdown(udp_chan, TRUE, nullptr); // closes fd
    g_io_channel_unref(udp_chan);
    return rc;
}