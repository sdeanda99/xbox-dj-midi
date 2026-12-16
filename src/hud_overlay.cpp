// xbox-dj-hud: always-on-top, click-through Wayland HUD for xbox-dj-midi.
//
// Listens for compact JSON state snapshots on UDP 127.0.0.1:45821 (broadcast
// by xbox-dj-midi --monitor) and renders a dark translucent pill in the
// layer-shell OVERLAY layer, Mixxx LateNight style:
//   1) deck badge + LARGE focused control name + status/mode badge
//   2) live level bar on [KNOB] nodes, "A = Trigger" hint on [BTN] nodes
//   3) 4-way directional compass (UP / LEFT / RIGHT / DOWN neighbour labels)
//   4) compact crossfader bar (D1 <-> D2)
//
// The surface has an EMPTY input region, so every mouse click passes straight
// through to Mixxx underneath. Keyboard mode is NONE; exclusive zone 0.
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <glib-unix.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>

namespace {

constexpr int kHudPort = 45821;

struct HudState {
    bool connected = false;
    int deck = 1;             // 1, 2, or 0 (master)
    std::string label;        // focused node label
    std::string kind;         // "knob" | "btn"
    int value = 0;            // latched knob value 0..127
    int pct = 0;              // value as percent
    int xfade = 64;           // crossfader 0..127
    bool x_loop = false;      // X held (loop-size mode)
    std::string flash;        // held face button: "A" / "B" / "X" / "Y" / ""
    std::string up, down, left, right;
};

HudState g_state;
GtkWidget *g_deck_badge = nullptr;
GtkWidget *g_title = nullptr;
GtkWidget *g_status = nullptr;
GtkWidget *g_bar = nullptr; // GtkProgressBar (knob level)
GtkWidget *g_hint = nullptr; // "A = Trigger" label (btn)
GtkWidget *g_compass = nullptr;
GtkWidget *g_xfade_bar = nullptr;

// ---------------------------------------------------------------------------
// Tiny fixed-shape JSON reader (payload is produced by hud_tx.cpp; no library
// dependency needed for this one-line snapshot).
// ---------------------------------------------------------------------------
bool json_bool(const char *json, const char *key) {
    const std::string pat = std::string("\"") + key + "\":true";
    return std::strstr(json, pat.c_str()) != nullptr;
}

int json_int(const char *json, const char *key, int dflt) {
    const std::string pat = std::string("\"") + key + "\":";
    const char *p = std::strstr(json, pat.c_str());
    if (p == nullptr) return dflt;
    return std::atoi(p + pat.size());
}

void json_str(const char *json, const char *key, std::string &out) {
    const std::string pat = std::string("\"") + key + "\":\"";
    const char *p = std::strstr(json, pat.c_str());
    out.clear();
    if (p == nullptr) return;
    p += pat.size();
    while (*p != '\0' && *p != '"') out.push_back(*p++);
}

void parse_state(const char *json) {
    g_state.connected = json_bool(json, "connected");
    g_state.deck = json_int(json, "deck", g_state.deck);
    g_state.value = json_int(json, "value", g_state.value);
    g_state.pct = json_int(json, "pct", g_state.value * 100 / 127);
    g_state.xfade = json_int(json, "xfade", g_state.xfade);
    g_state.x_loop = json_bool(json, "x_loop");
    json_str(json, "label", g_state.label);
    json_str(json, "kind", g_state.kind);
    json_str(json, "flash", g_state.flash);
    json_str(json, "up", g_state.up);
    json_str(json, "down", g_state.down);
    json_str(json, "left", g_state.left);
    json_str(json, "right", g_state.right);
}

std::string upper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

const char *dash_if_empty(const std::string &s) {
    return s.empty() ? "\xe2\x80\x94" : s.c_str(); // em dash for boundaries
}

// ---------------------------------------------------------------------------
// UI refresh (always called from the GLib main loop thread)
// ---------------------------------------------------------------------------
void apply_state() {
    const HudState &s = g_state;

    // 1) Deck badge (cyan D1 / orange D2 / purple master).
    const char *deck_txt, *deck_col;
    if (s.deck == 1) { deck_txt = "DECK 1"; deck_col = "#22d3ee"; }
    else if (s.deck == 2) { deck_txt = "DECK 2"; deck_col = "#fb923c"; }
    else { deck_txt = "MASTER"; deck_col = "#a78bfa"; }
    char badge[64];
    std::snprintf(badge, sizeof(badge),
                  "<span foreground=\"%s\" weight=\"800\">%s</span>", deck_col, deck_txt);
    gtk_label_set_markup(GTK_LABEL(g_deck_badge), badge);

    // LARGE focused control name: "> PLAY D1 <" / "> FILTER D1  52% <".
    const bool knob = s.kind == "knob";
    char title[128];
    if (knob)
        std::snprintf(title, sizeof(title), "&gt; %s&#160;&#160;%d%% &lt;",
                      upper(s.label).c_str(), s.pct);
    else
        std::snprintf(title, sizeof(title), "&gt; %s &lt;", upper(s.label).c_str());
    gtk_label_set_markup(GTK_LABEL(g_title), title);

    // Status / mode badge.
    const char *status_txt, *status_col;
    if (!s.connected) { status_txt = "WAITING FOR PAD"; status_col = "#facc15"; }
    else if (s.x_loop) { status_txt = "X: LOOP SIZE"; status_col = "#fb923c"; }
    else if (knob) { status_txt = "LIVE"; status_col = "#22d3ee"; }
    else { status_txt = "PRESS A"; status_col = "#4ade80"; }
    char status[96];
    std::snprintf(status, sizeof(status),
                  "<span foreground=\"%s\" weight=\"700\">[%s]</span>",
                  status_col, status_txt);
    gtk_label_set_markup(GTK_LABEL(g_status), status);

    // 2) Level bar on knobs, action hint on buttons.
    gtk_widget_set_visible(g_bar, knob);
    gtk_widget_set_visible(g_hint, !knob);
    if (knob) {
        double frac = std::clamp(s.pct / 100.0, 0.0, 1.0);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(g_bar), frac);
    }

    // 3) Directional compass.
    char compass[256];
    std::snprintf(compass, sizeof(compass), "UP: %s   |   LEFT: %s   |   RIGHT: %s   |   DOWN: %s",
                  dash_if_empty(upper(s.up)), dash_if_empty(upper(s.left)),
                  dash_if_empty(upper(s.right)), dash_if_empty(upper(s.down)));
    gtk_label_set_text(GTK_LABEL(g_compass), compass);

    // 4) Crossfader bar.
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(g_xfade_bar),
                                  std::clamp(s.xfade / 127.0, 0.0, 1.0));
}

// ---------------------------------------------------------------------------
// UDP listener (non-blocking, GLib main-loop driven)
// ---------------------------------------------------------------------------
gboolean on_udp(GIOChannel *src, GIOCondition, gpointer) {
    const gint fd = g_io_channel_unix_get_fd(src);
    char buf[1024];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break; // EAGAIN or closed: keep watching
        buf[n] = '\0';
        parse_state(buf);
        apply_state();
    }
    return G_SOURCE_CONTINUE;
}

gboolean on_signal(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_CONTINUE;
}

// ---------------------------------------------------------------------------
// Window construction
// ---------------------------------------------------------------------------
void on_realize(GtkWidget *win, gpointer) {
    // Click-through: an EMPTY input region makes every pointer event fall
    // through to the windows underneath (Mixxx).
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(win));
    if (surf == nullptr) return;
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surf, empty);
    cairo_region_destroy(empty);
}

GtkWidget *make_progress_bar(double frac) {
    GtkWidget *bar = gtk_progress_bar_new();
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), frac);
    gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(bar, TRUE);
    return bar;
}

const char *kCss =
    "window { background: transparent; }\n"
    ".pill {\n"
    "  background: rgba(16, 18, 24, 0.86);\n"
    "  border: 1px solid rgba(255, 255, 255, 0.14);\n"
    "  border-radius: 16px;\n"
    "  padding: 10px 20px;\n"
    "}\n"
    ".title { font-size: 21px; font-weight: 800; color: #f4f4f5; }\n"
    ".compass { font-family: monospace; font-size: 13px; color: #a1a1aa; }\n"
    ".hint { color: #4ade80; font-weight: 700; }\n"
    ".xfade-side { color: #d4d4d8; font-weight: 700; }\n"
    "progressbar trough { background: rgba(255, 255, 255, 0.10); min-height: 10px;"
    " border-radius: 6px; }\n"
    "progressbar progress { background: #22d3ee; border-radius: 6px; min-height: 10px; }\n";

void on_activate(GtkApplication *app, gpointer) {
    // LateNight-ish dark theme for the pill (display exists once activated).
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, kCss);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
                                               GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(win), "xbox-dj-hud");
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);

    // Layer-shell: top overlay, no keyboard grab, no exclusive zone.
    gtk_layer_init_for_window(GTK_WINDOW(win));
    gtk_layer_set_layer(GTK_WINDOW(win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    // Left+right anchors stretch the surface so the pill can center itself.
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(GTK_WINDOW(win), GTK_LAYER_SHELL_EDGE_TOP, 8);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(win), 0);
    g_signal_connect(win, "realize", G_CALLBACK(on_realize), nullptr);

    // Dark translucent pill (LateNight style).
    GtkWidget *pill = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(pill, "pill");
    gtk_widget_set_halign(pill, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(pill, GTK_ALIGN_START);
    gtk_window_set_child(GTK_WINDOW(win), pill);

    // Row 1: deck badge + title + status.
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_margin_start(header, 4);
    gtk_widget_set_margin_end(header, 4);
    g_deck_badge = gtk_label_new(nullptr);
    g_title = gtk_label_new(nullptr);
    gtk_widget_add_css_class(g_title, "title");
    gtk_label_set_xalign(GTK_LABEL(g_title), 0.0f);
    g_status = gtk_label_new(nullptr);
    gtk_box_append(GTK_BOX(header), g_deck_badge);
    gtk_box_append(GTK_BOX(header), g_title);
    gtk_box_append(GTK_BOX(header), g_status);
    gtk_box_append(GTK_BOX(pill), header);

    // Row 2: knob level bar OR button action hint.
    g_bar = make_progress_bar(0.5);
    g_hint = gtk_label_new("A = Trigger");
    gtk_widget_add_css_class(g_hint, "hint");
    gtk_box_append(GTK_BOX(pill), g_bar);
    gtk_box_append(GTK_BOX(pill), g_hint);

    // Row 3: directional compass.
    g_compass = gtk_label_new(nullptr);
    gtk_widget_add_css_class(g_compass, "compass");
    gtk_label_set_xalign(GTK_LABEL(g_compass), 0.0f);
    gtk_box_append(GTK_BOX(pill), g_compass);

    // Row 4: crossfader D1 <-> D2.
    GtkWidget *xfade_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *d1 = gtk_label_new("D1");
    gtk_widget_add_css_class(d1, "xfade-side");
    GtkWidget *d2 = gtk_label_new("D2");
    gtk_widget_add_css_class(d2, "xfade-side");
    g_xfade_bar = make_progress_bar(64.0 / 127.0);
    gtk_widget_set_size_request(g_xfade_bar, 220, -1);
    gtk_box_append(GTK_BOX(xfade_row), d1);
    gtk_box_append(GTK_BOX(xfade_row), g_xfade_bar);
    gtk_box_append(GTK_BOX(xfade_row), d2);
    gtk_box_append(GTK_BOX(pill), xfade_row);

    apply_state();
    gtk_window_present(GTK_WINDOW(win));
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
    if (::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

} // namespace

int main(int argc, char **argv) {
    const int fd = udp_socket();
    if (fd < 0) {
        std::fprintf(stderr, "xbox-dj-hud: cannot bind UDP 127.0.0.1:%d\n", kHudPort);
        return 1;
    }
    // g_io_add_watch (not g_unix_fd_add): the callback receives the channel,
    // from which we recover the fd.
    GIOChannel *udp_chan = g_io_channel_unix_new(fd);
    g_io_add_watch(udp_chan, G_IO_IN, on_udp, nullptr);

    GtkApplication *app = gtk_application_new("org.xboxdj.hud", G_APPLICATION_NON_UNIQUE);
    g_unix_signal_add(SIGINT, on_signal, app);
    g_unix_signal_add(SIGTERM, on_signal, app);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), nullptr);

    const int rc = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    g_io_channel_shutdown(udp_chan, TRUE, nullptr); // closes fd
    g_io_channel_unref(udp_chan);
    return rc;
}
