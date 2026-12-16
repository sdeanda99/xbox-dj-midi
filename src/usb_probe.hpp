// Device diagnostics: SDL3 gamepads, /dev/input, /sys/bus/usb, Xbox DJ dongle detection.
#pragma once

#include <string>
#include <vector>

namespace xboxdj {

struct ProbeFinding {
    std::string path;   // e.g. /dev/input/js0 or a sysfs device path
    std::string detail; // human-readable description
};

struct ProbeReport {
    std::vector<ProbeFinding> gamepads; // SDL3 gamepads (empty if SDL not initialized)
    std::vector<ProbeFinding> js;       // /dev/input/js*
    std::vector<ProbeFinding> events;   // /dev/input/event*
    std::vector<ProbeFinding> hidraw;   // /dev/hidraw*
    std::vector<ProbeFinding> usb;      // /sys/bus/usb/devices/*
    bool dongle_present = false;        // USB 1a34:f517 seen in sysfs
    bool idle_mode = false;             // dongle present but no SDL gamepad surfaced
    bool udev_rule_present = false;     // /etc/udev/rules.d/99-xbox-dj-dongle.rules
    std::string guidance;               // actionable next steps (empty when healthy)
};

// `use_sdl` may be false when SDL is not initialized (probe still scans the FS).
ProbeReport probe_devices(bool use_sdl);

std::string format_probe_report(const ProbeReport& report);

} // namespace xboxdj
