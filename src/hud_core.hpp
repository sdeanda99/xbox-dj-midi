// Shared part of the xbox-dj-hud overlay: state protocol, box layout and Cairo
// painting. Included by exactly one platform backend (hud_overlay.cpp on
// Wayland/Hyprland, hud_macos.mm on macOS), which tracks the Mixxx window into
// g_hypr and hosts the transparent click-through surface.
#pragma once
#include <glib.h>
#include <json-glib/json-glib.h>
#include <pango/pangocairo.h>

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <unordered_map>

#ifdef __APPLE__
#define XBOXDJ_MTIME_NSEC(st) ((st).st_mtimespec.tv_nsec)
#else
#define XBOXDJ_MTIME_NSEC(st) ((st).st_mtim.tv_nsec)
#endif

namespace {

constexpr int kHudPort = 45821;
constexpr int kPollMs = 120;                        // window / layout poll
constexpr unsigned long long kUdpTimeoutMs = 2000;  // auto-hide after silence
constexpr double kBorderPx = 2.75;                  // crisp highlight border

struct Rgb {
    double r, g, b;
};
constexpr Rgb kCyan  {0x22 / 255.0, 0xd3 / 255.0, 0xee / 255.0}; // #22d3ee D1
constexpr Rgb kOrange{0xfb / 255.0, 0x92 / 255.0, 0x3c / 255.0}; // #fb923c D2
constexpr Rgb kPurple{0xa7 / 255.0, 0x8b / 255.0, 0xfa / 255.0}; // #a78bfa master
constexpr Rgb kGreen {0x4a / 255.0, 0xde / 255.0, 0x80 / 255.0}; // #4ade80 A/B/Y
constexpr Rgb kRed   {0xf8 / 255.0, 0x71 / 255.0, 0x71 / 255.0}; // #f87171 CLR HC*
constexpr Rgb kGold  {0xfa / 255.0, 0xcc / 255.0, 0x15 / 255.0}; // #facc15 RESET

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
    int deck = 1;          // 1, 2 or 0 (master / crossfader)
    std::string id;        // node id, e.g. "D1_VOL" / "CROSSFADER"
    std::string label;     // e.g. "Vol D1"
    std::string kind;      // "knob" | "btn"
    int value = 0;         // latched knob value 0..127
    int pct = 0;           // value as percent
    int xfade = 64;
    bool x_loop = false;   // X held (loop-size mode)
    std::string flash;     // held face button: "A" / "B" / "X" / "Y" / ""
    std::string event;     // timed event: "RESET D1", "CLR HC3", ...
    std::string up, down, left, right;
    bool lib_mode = false;
    int lib_stage = 0; // 0 off, 1 sidebar, 2 tracks, 3 deck pick
    int lib_deck = 1;  // deck the picker will load
    int scratch = 0;   // bit 0 = deck 1, bit 1 = deck 2
    int ovr_deck = 0;  // 1 = LB, 2 = RB, 0 = none
    bool vol_swap = false; // LB+RB dual-volume lever swap
    int d1_vol = 100;
    int d2_vol = 100;
};

HudState g_state;
unsigned long long g_last_udp_ms = 0;
bool g_was_visible = false;
void request_redraw(); // provided by the platform backend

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

void parse_state(const char* json) {
    g_state.connected = json_bool(json, "connected");
    g_state.deck = json_int(json, "deck", g_state.deck);
    g_state.value = json_int(json, "value", g_state.value);
    g_state.pct = json_int(json, "pct", g_state.value * 100 / 127);
    g_state.xfade = json_int(json, "xfade", g_state.xfade);
    g_state.x_loop = json_bool(json, "x_loop");
    json_str(json, "id", g_state.id);
    json_str(json, "label", g_state.label);
    json_str(json, "kind", g_state.kind);
    json_str(json, "flash", g_state.flash);
    json_str(json, "event", g_state.event);
    json_str(json, "up", g_state.up);
    json_str(json, "down", g_state.down);
    json_str(json, "left", g_state.left);
    json_str(json, "right", g_state.right);
    g_state.lib_mode = json_bool(json, "lib_mode");
    // Older bridges omit lib_stage. A live library then means the track list.
    if (json_val(json, "lib_stage") == nullptr)
        g_state.lib_stage = g_state.lib_mode ? 2 : 0;
    else
        g_state.lib_stage = json_int(json, "lib_stage", 0);
    g_state.lib_deck = json_int(json, "lib_deck", g_state.deck == 2 ? 2 : 1);
    g_state.scratch = json_int(json, "scratch", 0);
    g_state.ovr_deck = json_int(json, "ovr_deck", 0);
    g_state.vol_swap = json_bool(json, "vol_swap");
    g_state.d1_vol = json_int(json, "d1_vol", g_state.d1_vol);
    g_state.d2_vol = json_int(json, "d2_vol", g_state.d2_vol);
}

// ---------------------------------------------------------------------------
// Control-box layout (37 entries), reloaded when the file mtime changes
// ---------------------------------------------------------------------------
struct CtrlBox {
    double ax = 0; // 0 left, 0.5 center, 1 right, or a two-width fraction
    double dx = 0, dy = 0, w = 0, h = 0;
};

std::unordered_map<std::string, CtrlBox> g_layout;
double g_menubar_dy = 0;   // Qt menu-bar inset; 0 while Mixxx hides the bar
double g_window_ref_h = 846.0;
double g_window_ay = 0.0;
bool g_hide_menubar = false;
// Optional "_window" keys for layouts measured on another platform. The
// defaults are the original Linux values.
double g_titlebar_h = 28.0;    // macOS window title bar above the Mixxx content
double g_lib_y = 412.0;        // top of the library area at ref_h
double g_lib_side_frac = 0.0;  // sidebar width / window width; 0 = min(268, 22%)
struct stat g_layout_st{};
bool g_layout_st_valid = false;
struct stat g_mixxx_cfg_st{};
bool g_mixxx_cfg_st_valid = false;

std::string layout_path() {
    const char* home = g_get_home_dir();
    return home ? std::string(home) + "/.config/xbox-dj-midi/hud_layout.json"
                : std::string();
}

bool load_layout(const std::string& path) {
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
                JsonObject* meta = json_object_get_object_member(root, name);
                if (meta != nullptr && std::strcmp(name, "_window") == 0) {
                    if (json_object_has_member(meta, "ref_h"))
                        g_window_ref_h = json_object_get_double_member(meta, "ref_h");
                    if (json_object_has_member(meta, "ay"))
                        g_window_ay = json_object_get_double_member(meta, "ay");
                    if (json_object_has_member(meta, "titlebar_h"))
                        g_titlebar_h = json_object_get_double_member(meta, "titlebar_h");
                    if (json_object_has_member(meta, "lib_y"))
                        g_lib_y = json_object_get_double_member(meta, "lib_y");
                    if (json_object_has_member(meta, "lib_side_frac"))
                        g_lib_side_frac = json_object_get_double_member(meta, "lib_side_frac");
                    if (json_object_has_member(meta, "menubar_dy"))
                        g_menubar_dy = json_object_get_double_member(meta, "menubar_dy");
                    else if (json_object_has_member(meta, "floating_dy"))
                        g_menubar_dy = json_object_get_double_member(meta, "floating_dy");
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
    g_layout = std::move(next);
    if (dbg()) g_print("xbox-dj-hud: layout %zu boxes from %s\n", g_layout.size(), path.c_str());
    return true;
}

void check_layout() {
    const std::string path = layout_path();
    if (path.empty()) return;
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) {
        g_layout_st_valid = false;
        return;
    }
    const bool changed = !g_layout_st_valid || st.st_mtime != g_layout_st.st_mtime ||
                         XBOXDJ_MTIME_NSEC(st) != XBOXDJ_MTIME_NSEC(g_layout_st);
    if (!changed) return;
    g_layout_st = st;
    g_layout_st_valid = true;
    if (load_layout(path)) request_redraw();
}

// hide_menubar is "1" or "0" under [Config]. A missing file or key is false.
bool read_hide_menubar(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (f == nullptr) return false;
    char line[512];
    bool in_config = false;
    bool hide = false;
    while (std::fgets(line, sizeof(line), f) != nullptr) {
        const char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') continue;
        if (*p == '[') {
            in_config = std::strncmp(p, "[Config]", 8) == 0;
            continue;
        }
        if (!in_config) continue;
        if (std::strncmp(p, "hide_menubar", 12) != 0) continue;
        const char sep = p[12];
        if (sep != ' ' && sep != '\t' && sep != '=' && sep != '\0' && sep != '\n' && sep != '\r')
            continue;
        p += 12;
        while (*p == ' ' || *p == '\t' || *p == '=') ++p;
        hide = (*p == '1');
        break;
    }
    std::fclose(f);
    return hide;
}

std::string mixxx_cfg_path() {
    const char* home = g_get_home_dir();
    return home ? std::string(home) + "/.mixxx/mixxx.cfg" : std::string();
}

// Stat every poll; re-read the cfg only when its mtime changes.
[[maybe_unused]] void check_mixxx_cfg() {
    const std::string path = mixxx_cfg_path();
    if (path.empty()) {
        g_hide_menubar = false;
        return;
    }
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) {
        g_mixxx_cfg_st_valid = false;
        g_hide_menubar = false;
        return;
    }
    const bool changed = !g_mixxx_cfg_st_valid || st.st_mtime != g_mixxx_cfg_st.st_mtime ||
                         XBOXDJ_MTIME_NSEC(st) != XBOXDJ_MTIME_NSEC(g_mixxx_cfg_st);
    if (!changed) return;
    g_mixxx_cfg_st = st;
    g_mixxx_cfg_st_valid = true;
    g_hide_menubar = read_hide_menubar(path);
}

struct HudWindow {
    bool ok = false;          // last poll completed
    bool have_mixxx = false;  // a Mixxx window exists
    bool floating = false;    // j/clients "floating" of the tracked main window
    int mixxx_ws = -1;
    int active_ws = -1;
    double win_x = 0, win_y = 0, win_w = 0, win_h = 0; // logical, monitor-relative
    double scale = 1.0;
    int mon_w_log = 0, mon_h_log = 0; // monitor size in logical px (tag clamping)
};
HudWindow g_hypr; // the tracked Mixxx window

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
              double bh, Rgb col) {
    std::string text;
    bool bar = false;
    if (s.x_loop) {
        text = "X: Loop Size";
    } else if (s.id == "D1_RATE" || s.id == "D2_RATE") {
        text = upper(s.label) + " (REL)  R3: Reset";
    } else if (s.kind == "knob") {
        text = upper(s.label) + " " + std::to_string(s.pct) + "%";
        bar = true;
    } else if (s.id == "D1_CUE" || s.id == "D2_CUE") {
        text = "A: Cue  |  Hold A + B/M2: Cue->Play";
    } else if (s.id.find("_HC") != std::string::npos) {
        text = "A: Press  R3: Clear";
    } else {
        text = "A: Press";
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

// Box top-left for a layout entry, in Cairo (logical) coordinates.
void box_pos(const CtrlBox& b, double& x, double& y) {
    const double eff_w = std::max(g_hypr.win_w, 1280.0);
    x = g_hypr.win_x + b.ax * eff_w + b.dx;
    y = g_hypr.win_y + b.dy + g_window_ay * (g_hypr.win_h - g_window_ref_h) + (g_hide_menubar ? 0.0 : g_menubar_dy);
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

// Deck-picker card centered on the tracks pane. The selected pill glows in
// that deck's color; the other pill stays dim.
void draw_deck_picker(cairo_t* cr, double pane_x, double pane_y, double pane_w, double pane_h,
                      int lib_deck) {
    double cw = 420.0;
    double ch = 112.0;
    if (pane_w < cw) cw = std::max(80.0, pane_w);
    if (pane_h < ch) ch = std::max(48.0, pane_h);
    double mx = pane_x + (pane_w - cw) / 2.0;
    double my = pane_y + (pane_h - ch) / 2.0;
    // Short window: keep the card clear of the cheat sheet on the bottom edge.
    my = std::max(pane_y, std::min(my, pane_y + pane_h - ch - 56.0));
    if (g_hypr.mon_w_log > 0) {
        mx = std::clamp(mx, 3.0, std::max(3.0, g_hypr.mon_w_log - cw - 3.0));
        my = std::clamp(my, 3.0, std::max(3.0, g_hypr.mon_h_log - ch - 3.0));
    }
    const bool d1 = lib_deck == 1;
    const bool d2 = lib_deck == 2;
    const Rgb stroke = d1 ? kCyan : d2 ? kOrange : kPurple;

    rounded_rect(cr, mx, my, cw, ch, 12.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.94);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 2.0);
    cairo_set_source_rgba(cr, stroke.r, stroke.g, stroke.b, 0.95);
    cairo_stroke(cr);

    paint_centered(cr, "Sans Bold 11", "LOAD SELECTED SONG TO:",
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
    pill(px0, "DECK 1", d1, kCyan);
    pill(px0 + pill_w + gap, "DECK 2", d2, kOrange);

    paint_centered(cr, "Sans 9",
                   "Left Stick / LB / RB: Pick Deck  |  A: Load  |  B: Back",
                   mx + 8.0, my + ch - 24.0, cw - 16.0, 16.0, 0.82, 0.84, 0.88, 1.0);
}

// Library border over the sidebar or tracks pane, the deck-picker card,
// scratch jog rings, and the bumper-override pill. Drawn even when the
// focused id is missing.
void draw_mode_overlays(cairo_t* cr, const HudState& s) {
    const double y_adj = g_window_ay * (g_hypr.win_h - g_window_ref_h) +
                         (g_hide_menubar ? 0.0 : g_menubar_dy);
    if (s.lib_stage == 1 || s.lib_stage == 2 || s.lib_stage == 3) {
        const double side_w = g_lib_side_frac > 0.0 ? g_hypr.win_w * g_lib_side_frac
                                                    : std::min(268.0, g_hypr.win_w * 0.22);
        const double y = g_hypr.win_y + g_lib_y + y_adj;
        double x = g_hypr.win_x + 6.0;
        double w = side_w;
        if (s.lib_stage != 1) {
            x = g_hypr.win_x + side_w + 8.0;
            w = g_hypr.win_w - (x - g_hypr.win_x) - 6.0;
        }
        const double h = g_hypr.win_h - (y - g_hypr.win_y) - 6.0;
        if (w > 8.0 && h > 8.0) {
            draw_highlight(cr, x, y, w, h, kPurple, kBorderPx);
            if (s.lib_stage == 1) {
                draw_banner(cr, x, y + 8.0, w,
                            "LIBRARY: SIDEBAR  |  Stick: Browse / R: Expand  |  A: Open Tracks  |  B: Exit",
                            kPurple);
            } else if (s.lib_stage == 2) {
                draw_banner(cr, x, y + 8.0, w,
                            "LIBRARY: TRACKS  |  Stick: Pick Song  |  A: Choose Deck  |  B: Sidebar",
                            kPurple);
            } else {
                draw_deck_picker(cr, x, y, w, h, s.lib_deck);
            }
        }
    }
    auto jog = [&](const char* id, const char* label, Rgb col) {
        const auto jit = g_layout.find(id);
        if (jit == g_layout.end()) return;
        double jx = 0, jy = 0;
        box_pos(jit->second, jx, jy);
        draw_highlight(cr, jx, jy, jit->second.w, jit->second.h, col, kBorderPx);
        draw_banner(cr, jx - 24.0, jy - 30.0, jit->second.w + 48.0, label, col);
    };
    if ((s.scratch & 1) != 0) jog("D1_JOG", "SCRATCH D1", kCyan);
    if ((s.scratch & 2) != 0) jog("D2_JOG", "SCRATCH D2", kOrange);
    if (s.ovr_deck == 1 || s.ovr_deck == 2) {
        const char* which = s.ovr_deck == 1 ? "LB: DECK 1" : "RB: DECK 2";
        const std::string text = std::string(which) +
            "   Spin Stick: Scratch (CCW Fwd / CW Rew)  A: Cue (+B/M2 Play)"
            "  B: Loop  Y: Sync  M2: Play  M1: PFL  Up/Dn/Bk/St: HC1-4";
        draw_banner(cr, g_hypr.win_x, g_hypr.win_y + 8.0, g_hypr.win_w, text.c_str(), kGold);
    }
    if (s.vol_swap) {
        auto hl = [&](const char* id, Rgb col) {
            const auto kit = g_layout.find(id);
            if (kit == g_layout.end()) return;
            double kx = 0, ky = 0;
            box_pos(kit->second, kx, ky);
            draw_highlight(cr, kx, ky, kit->second.w, kit->second.h, col, kBorderPx);
        };
        hl("D1_VOL", kCyan);
        hl("D2_VOL", kOrange);
        char text[160];
        std::snprintf(text, sizeof(text),
                      "VOL SWAP  D1 %d%% <-> D2 %d%%   |   RStick: Swap Faders   |   R3: Deck Reset (keeps Gain & Rate)",
                      s.d1_vol, s.d2_vol);
        draw_banner(cr, g_hypr.win_x, g_hypr.win_y + 8.0, g_hypr.win_w, text, kGold);
    }
}

// Two-row combo bar docked on the bottom edge of the Mixxx window.
// Hidden with the HUD (caller already returned) and by XBOX_DJ_HUD_NO_CHEAT=1.
void draw_cheat_sheet(cairo_t* cr, const HudState&) {
    const char* off = std::getenv("XBOX_DJ_HUD_NO_CHEAT");
    if (off != nullptr && std::strcmp(off, "1") == 0) return;
    if (g_hypr.win_w < 64.0 || g_hypr.win_h < 48.0) return;

    const char* text =
        "COMBOS  |  Cue->Play: Hold A(Cue)+B/M2  |  DropCut: X+B(Play)/X+A(HC1)  |  Scratch: Hold LB/RB + Spin Stick (CCW Fwd / CW Rew)  |  VolSwap: LB+RB+RStick\n"
        "DECK    |  Loop: B  Size: Hold X+LStick  |  Reset(no Gain/Rate, SyncOff): LB+RB+R3  |  HC1-8: A=Hit R3=Clr  |  Off-Deck: Hold LB/RB + A/B/Y/M1/M2\n"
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

void paint_hud(cairo_t* cr) {
    if (!visible_now()) return; // fully transparent canvas (auto-hide)
    const HudState& s = g_state;
    if (dbg()) {
        static int n = 0;
        if ((n++ & 31) == 0)
            g_print("hud: +%llu draw #%d id=%s\n", now_ms(), n, s.id.c_str());
    }
    const auto it = g_layout.find(s.id);
    if (dbg()) {
        static int m = 0;
        if ((m++ & 31) == 0) {
            double dx0 = 0, dy0 = 0;
            if (it != g_layout.end()) box_pos(it->second, dx0, dy0);
            g_print("hud: +%llu box id='%s' found=%d at (%g,%g) win=(%g,%g %gx%g) float=%d udp=%llu ok=%d mix=%d ws=%d/%d\n",
                    now_ms(), s.id.c_str(), it != g_layout.end(), dx0, dy0, g_hypr.win_x,
                    g_hypr.win_y, g_hypr.win_w, g_hypr.win_h, static_cast<int>(g_hypr.floating),
                    g_last_udp_ms, g_hypr.ok, g_hypr.have_mixxx, g_hypr.mixxx_ws, g_hypr.active_ws);
        }
    }
    if (it != g_layout.end()) {
    Rgb col = s.deck == 1 ? kCyan : s.deck == 2 ? kOrange : kPurple;
    if (s.flash == "A" || s.flash == "B" || s.flash == "Y") col = kGreen;
    const bool clr = s.event.rfind("CLR HC", 0) == 0;
    const bool rst = s.event.rfind("RESET D", 0) == 0;
    if (clr) col = kRed;
    if (rst) col = kGold;

    double bx, by;
    box_pos(it->second, bx, by);
    draw_highlight(cr, bx, by, it->second.w, it->second.h, col, kBorderPx);

    // RESET D1/D2: EQ, filter, volume, and sync light up gold. Gain & Rate stay dark.
    if (rst) {
        static const char* kDeckKnobs[2][6] = {
            {"D1_EQ_HIGH", "D1_EQ_MID", "D1_EQ_LOW", "D1_FILTER", "D1_VOL", "D1_SYNC"},
            {"D2_EQ_HIGH", "D2_EQ_MID", "D2_EQ_LOW", "D2_FILTER", "D2_VOL", "D2_SYNC"},
        };
        const int deck = s.event[7] == '2' ? 1 : 0;
        for (const char* kid : kDeckKnobs[deck]) {
            const auto kit = g_layout.find(kid);
            if (kit == g_layout.end()) continue;
            double kx, ky;
            box_pos(kit->second, kx, ky);
            draw_highlight(cr, kx, ky, kit->second.w, kit->second.h, kGold, 2.0);
        }
    }

    draw_tag(cr, s, bx, by, it->second.w, it->second.h, col);
    }
    // Calibration aid: outline every box in the layout at once.
    if (g_getenv("XBOX_DJ_HUD_SHOW_ALL") != nullptr) {
        for (const auto& [name, box] : g_layout) {
            double ax = 0, ay = 0;
            box_pos(box, ax, ay);
            cairo_set_line_width(cr, 1.0);
            cairo_set_source_rgba(cr, kGreen.r, kGreen.g, kGreen.b, 1.0);
            rounded_rect(cr, ax, ay, box.w, box.h, 3.0);
            cairo_stroke(cr);
        }
    }
    draw_mode_overlays(cr, s);
    draw_cheat_sheet(cr, s);
}

} // namespace
