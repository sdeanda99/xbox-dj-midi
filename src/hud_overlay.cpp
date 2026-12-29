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

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "hud_core.hpp"

namespace {

GtkWidget* g_area = nullptr;

void request_redraw() {
    if (g_area != nullptr) gtk_widget_queue_draw(g_area);
}

// ---------------------------------------------------------------------------
// Hyprland IPC
// ---------------------------------------------------------------------------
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
    g_hypr.mon_w_log = have_mon ? static_cast<int>(mon_w) : 0;
    g_hypr.mon_h_log = have_mon ? static_cast<int>(mon_h) : 0;
    g_hypr.win_x = cx - mon_x; // j/clients at/size are logical px (see header)
    g_hypr.win_y = cy - mon_y;
    g_hypr.win_w = cw;
    g_hypr.win_h = chh;
    g_hypr.ok = true;
}

void on_draw(GtkDrawingArea*, cairo_t* cr, int, int, gpointer) {
    paint_hud(cr);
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
    g_object_unref(app);
    g_io_channel_shutdown(udp_chan, TRUE, nullptr); // closes fd
    g_io_channel_unref(udp_chan);
    return rc;
}