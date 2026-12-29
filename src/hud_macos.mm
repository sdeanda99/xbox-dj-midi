// xbox-dj-hud for macOS: a transparent, click-through, always-on-top Cocoa
// window that draws the focused control's highlight on the Mixxx window.
// Painting and the UDP protocol are shared with Linux (hud_core.hpp).
//
// The Mixxx window is found with CGWindowListCopyWindowInfo (owner name and
// bounds need no Screen Recording or Accessibility permission). Bounds are
// global points with a top-left origin; they include the title bar, which is
// removed here so that layout coordinates are relative to the Mixxx content.
#import <Cocoa/Cocoa.h>
#include <cairo-quartz.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "hud_core.hpp"

@class HudView;

namespace {

NSWindow* g_window = nil;
HudView* g_view = nil;

} // namespace

@interface HudView : NSView
@end

@implementation HudView
// Top-left origin, which is what the painter expects.
- (BOOL)isFlipped {
    return YES;
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    CGContextRef cg = [[NSGraphicsContext currentContext] CGContext];
    const NSSize size = self.bounds.size;
    CGContextClearRect(cg, self.bounds);
    cairo_surface_t* surface = cairo_quartz_surface_create_for_cg_context(
        cg, static_cast<unsigned>(size.width), static_cast<unsigned>(size.height));
    cairo_t* cr = cairo_create(surface);
    paint_hud(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
}
@end

namespace {

void request_redraw() {
    g_view.needsDisplay = YES;
}

// Height of a standard title bar; 0 when the window fills a whole screen.
double title_bar_height(const CGRect& r) {
    for (NSScreen* screen in [NSScreen screens]) {
        const NSSize s = screen.frame.size;
        if (r.size.width >= s.width && r.size.height >= s.height - 40.0) return 0.0;
    }
    return g_titlebar_h;
}

// The largest normal-level window owned by Mixxx that is on the current Space.
void poll_mixxx_window() {
    bool found = false;
    CGRect best = CGRectZero;
    NSArray* list = CFBridgingRelease(CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    for (NSDictionary* w in list) {
        NSString* owner = w[(id)kCGWindowOwnerName];
        if (owner == nil || [owner caseInsensitiveCompare:@"mixxx"] != NSOrderedSame) continue;
        if ([w[(id)kCGWindowLayer] intValue] != 0) continue;
        CGRect r;
        if (!CGRectMakeWithDictionaryRepresentation((CFDictionaryRef)w[(id)kCGWindowBounds], &r))
            continue;
        if (r.size.width < 600 || r.size.height < 350) continue; // dialogs
        if (!found || r.size.width * r.size.height > best.size.width * best.size.height) best = r;
        found = true;
    }

    g_hypr.ok = true;
    g_hypr.have_mixxx = found;
    // Only on-screen windows are listed, so "other Space" equals "not found".
    g_hypr.mixxx_ws = g_hypr.active_ws = 0;
    if (!found) return;

    // Cover the screen that holds the window's center.
    NSArray<NSScreen*>* screens = [NSScreen screens];
    if (screens.count == 0) return;
    const double primary_h = screens[0].frame.size.height;
    NSScreen* screen = screens[0];
    CGRect screen_cg = CGRectZero;
    for (NSScreen* s in screens) {
        const NSRect f = s.frame;
        const CGRect cg = CGRectMake(f.origin.x, primary_h - NSMaxY(f), f.size.width, f.size.height);
        if (s == screens[0]) screen_cg = cg;
        if (CGRectContainsPoint(cg, CGPointMake(CGRectGetMidX(best), CGRectGetMidY(best)))) {
            screen = s;
            screen_cg = cg;
        }
    }
    if (!NSEqualRects(g_window.frame, screen.frame)) [g_window setFrame:screen.frame display:YES];

    const double bar = title_bar_height(best);
    g_hypr.scale = screen.backingScaleFactor;
    g_hypr.mon_w_log = static_cast<int>(screen_cg.size.width);
    g_hypr.mon_h_log = static_cast<int>(screen_cg.size.height);
    g_hypr.win_x = best.origin.x - screen_cg.origin.x;
    g_hypr.win_y = best.origin.y - screen_cg.origin.y + bar;
    g_hypr.win_w = best.size.width;
    g_hypr.win_h = best.size.height - bar;
}

// The overlay covers a whole screen and its view is flipped, so painter (0,0)
// is the top-left of that screen.
void on_tick() {
    check_layout();
    poll_mixxx_window();
    const bool vis = visible_now();
    if (dbg() && vis != g_was_visible)
        g_print("xbox-dj-hud: %s win=(%g,%g %gx%g)\n", vis ? "VISIBLE" : "hidden",
                g_hypr.win_x, g_hypr.win_y, g_hypr.win_w, g_hypr.win_h);
    if (vis || vis != g_was_visible) request_redraw();
    g_was_visible = vis;
}

int udp_socket() {
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    ::fcntl(fd, F_SETFL, O_NONBLOCK);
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

void on_udp(int fd) {
    char buf[2048];
    for (;;) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = '\0';
        parse_state(buf);
        g_last_udp_ms = now_ms();
        request_redraw();
    }
}

} // namespace

int main() {
    const int fd = udp_socket();
    if (fd < 0) {
        std::fprintf(stderr, "xbox-dj-hud: cannot bind UDP 127.0.0.1:%d\n", kHudPort);
        return 1;
    }
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyAccessory; // no Dock icon

        // Font sizes in the painter assume 96 dpi, as on Linux.
        pango_cairo_font_map_set_resolution(
            PANGO_CAIRO_FONT_MAP(pango_cairo_font_map_get_default()), 96.0);

        g_window = [[NSWindow alloc] initWithContentRect:[NSScreen screens][0].frame
                                               styleMask:NSWindowStyleMaskBorderless
                                                 backing:NSBackingStoreBuffered
                                                   defer:NO];
        g_window.opaque = NO;
        g_window.backgroundColor = [NSColor clearColor];
        g_window.hasShadow = NO;
        g_window.ignoresMouseEvents = YES; // every click falls through to Mixxx
        g_window.level = NSStatusWindowLevel;
        g_window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                      NSWindowCollectionBehaviorFullScreenAuxiliary |
                                      NSWindowCollectionBehaviorStationary |
                                      NSWindowCollectionBehaviorIgnoresCycle;
        g_view = [[HudView alloc] initWithFrame:g_window.contentView.bounds];
        g_window.contentView = g_view;
        [g_window orderFrontRegardless];

        dispatch_source_t udp = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, fd, 0,
                                                       dispatch_get_main_queue());
        dispatch_source_set_event_handler(udp, ^{ on_udp(fd); });
        dispatch_resume(udp);

        dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                                         dispatch_get_main_queue());
        dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, kPollMs * NSEC_PER_MSEC,
                                  10 * NSEC_PER_MSEC);
        dispatch_source_set_event_handler(timer, ^{ on_tick(); });
        dispatch_resume(timer);

        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        [app run];
    }
    ::close(fd);
    return 0;
}
