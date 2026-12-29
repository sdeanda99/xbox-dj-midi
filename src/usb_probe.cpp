#include "usb_probe.hpp"

#include <SDL3/SDL.h>

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#endif

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <sstream>

namespace xboxdj {

namespace {

constexpr const char* kDongleVendor = "1a34";  // American Megatrends / Xbox-compatible receiver
constexpr const char* kDongleProduct = "f517"; // idle / receiver-update mode PID
#ifndef __APPLE__
constexpr const char* kUdevRule = "/etc/udev/rules.d/99-xbox-dj-dongle.rules";
#endif

#ifdef __APPLE__
int io_int(io_object_t dev, CFStringRef key) {
    int v = -1;
    CFTypeRef ref = IORegistryEntryCreateCFProperty(dev, key, kCFAllocatorDefault, 0);
    if (ref != nullptr) {
        if (CFGetTypeID(ref) == CFNumberGetTypeID())
            CFNumberGetValue(static_cast<CFNumberRef>(ref), kCFNumberIntType, &v);
        CFRelease(ref);
    }
    return v;
}

void scan_usb_iokit(ProbeReport& report) {
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOUSBHostDevice"),
                                     &it) != KERN_SUCCESS)
        return;
    while (const io_object_t dev = IOIteratorNext(it)) {
        char ids[16];
        std::snprintf(ids, sizeof(ids), "%04x:%04x", io_int(dev, CFSTR("idVendor")),
                      io_int(dev, CFSTR("idProduct")));
        io_name_t name = {};
        IORegistryEntryGetName(dev, name);
        report.usb.push_back({"usb", std::string(ids) + " '" + name + "'"});
        if (std::string(ids) == std::string(kDongleVendor) + ":" + kDongleProduct)
            report.dongle_present = true;
        IOObjectRelease(dev);
    }
    IOObjectRelease(it);
}
#endif

#ifndef __APPLE__
std::string read_first_line(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (f == nullptr) return {};
    char buf[256];
    std::string out{std::fgets(buf, sizeof(buf), f) != nullptr ? buf : ""};
    std::fclose(f);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}


void scan_dev_input(ProbeReport& report) {
    DIR* dir = :: opendir("/dev/input");
    if (dir == nullptr) return;
    while (const dirent* ent = :: readdir(dir)) {
        const std::string name{ent->d_name};
        const std::string path = std::string("/dev/input/") + name;
        struct stat st;
        if (:: stat(path.c_str(), &st) != 0) continue;
        if (name.rfind("js", 0) == 0) {
            report.js.push_back({path, "joystick character device"});
        } else if (name.rfind("event", 0) == 0) {
            report.events.push_back({path, "input event device"});
        }
    }
    :: closedir(dir);
}

void scan_hidraw(ProbeReport& report) {
    DIR* dir = :: opendir("/dev");
    if (dir == nullptr) return;
    while (const dirent* ent = :: readdir(dir)) {
        const std::string name{ent->d_name};
        if (name.rfind("hidraw", 0) != 0) continue;
        const std::string path = std::string("/dev/") + name;
        struct stat st;
        if (:: stat(path.c_str(), &st) != 0) continue;
        report.hidraw.push_back({path, "hidraw device (raw HID)"});
    }
    :: closedir(dir);
}

void scan_usb_sysfs(ProbeReport& report) {
    DIR* dir = :: opendir("/sys/bus/usb/devices");
    if (dir == nullptr) return;
    while (const dirent* ent = :: readdir(dir)) {
        const std::string name{ent->d_name};
        if (name == "." || name == "..") continue;
        const std::string base = std::string("/sys/bus/usb/devices/") + name;
        const std::string vendor = read_first_line(base + "/idVendor");
        if (vendor.empty()) continue; // not a device node (e.g. usb1)
        const std::string product = read_first_line(base + "/idProduct");
        const std::string prod_name = read_first_line(base + "/product");
        std::ostringstream os;
        os << vendor << ":" << product;
        if (!prod_name.empty()) os << " '" << prod_name << "'";
        report.usb.push_back({base, os.str()});
        if (vendor == kDongleVendor && product == kDongleProduct) {
            report.dongle_present = true;
        }
    }
    :: closedir(dir);
}

#endif // !__APPLE__

void scan_sdl_gamepads(ProbeReport& report) {
    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return;
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (ids == nullptr) return;
    for (int i = 0; i < count; ++i) {
        const char* name = SDL_GetGamepadNameForID(ids[i]);
        const Uint16 vendor = SDL_GetGamepadVendorForID(ids[i]);
        const Uint16 product = SDL_GetGamepadProductForID(ids[i]);
        std::ostringstream os;
        os << (name != nullptr ? name : "?") << " (usb " << std::hex << vendor << ":"
           << product << std::dec << ")";
        report.gamepads.push_back({std::to_string(ids[i]), os.str()});
    }
    SDL_free(ids);
}

} // namespace

ProbeReport probe_devices(bool use_sdl) {
    ProbeReport report;
    if (use_sdl) scan_sdl_gamepads(report);
#ifdef __APPLE__
    scan_usb_iokit(report);
#else
    scan_dev_input(report);
    scan_hidraw(report);
    scan_usb_sysfs(report);
    report.udev_rule_present = :: access(kUdevRule, R_OK) == 0;
#endif

    report.idle_mode = report.dongle_present && report.gamepads.empty();

#ifdef __APPLE__
    if (report.gamepads.empty()) {
        report.guidance =
            "No gamepad found. Plug in the controller or its USB receiver (or pair it over\n"
            "Bluetooth), power it on, then re-run:  xbox-dj-midi --check-device";
    }
    return report;
#endif

    if (report.idle_mode) {
        report.guidance =
            "Xbox DJ dongle 1a34:f517 detected but no SDL3 gamepad surfaced — the receiver is\n"
            "in idle (receiver-update) mode. Try, in order:\n"
            "  1. Unplug the dongle, wait ~5 s, plug it back in (power-cycle the receiver).\n"
            "  2. Press the connect/pair button on the dongle or on the controller.\n"
            "  3. Check the kernel log:  dmesg | grep -iE '1a34|hidraw|usb' | tail -20\n"
            "     Look for a 'hidraw: hidrawN' line for 1a34:f517.\n"
            "  4. If /dev/hidraw* exists but no /dev/input/js* appears, the udev rule may not\n"
            "     be applied:  sudo udevadm control --reload-rules && sudo udevadm trigger\n"
            "     (this tool never runs sudo itself).\n"
            "  5. Re-run:  xbox-dj-midi --check-device";
    } else if (!report.dongle_present && report.gamepads.empty()) {
        report.guidance =
            "No Xbox DJ dongle (1a34:f517) and no SDL3 gamepad found. Plug in the dongle,\n"
            "then re-run this check. If it is detected but still idle, see the idle-mode\n"
            "guidance above after a replug.";
    } else if (!report.dongle_present && !report.gamepads.empty()) {
        report.guidance =
            "A gamepad is connected, but it is not the 1a34:f517 Xbox DJ dongle.\n"
            "Proceeding with it may work for basic mapping; verify button layout.";
    }

    return report;
}

std::string format_probe_report(const ProbeReport& report) {
    std::ostringstream os;
    os << "=== xbox-dj-midi device check ===\n";

    os << "SDL3 gamepads (" << report.gamepads.size() << "):\n";
    if (report.gamepads.empty()) {
        os << "  (none)\n";
    } else {
        for (const auto& g : report.gamepads) os << "  [" << g.path << "] " << g.detail << "\n";
    }

#ifndef __APPLE__
    os << "/dev/input (" << report.js.size() << " js, " << report.events.size() << " event):\n";
    for (const auto& d : report.js) os << "  " << d.path << " — " << d.detail << "\n";
    for (const auto& d : report.events) os << "  " << d.path << " — " << d.detail << "\n";
    if (report.js.empty() && report.events.empty()) os << "  (none)\n";

    os << "/dev/hidraw (" << report.hidraw.size() << "):\n";
    if (report.hidraw.empty()) {
        os << "  (none)\n";
    } else {
        for (const auto& d : report.hidraw) os << "  " << d.path << " — " << d.detail << "\n";
    }

#endif
    os << "USB devices (" << report.usb.size() << "):\n";
    if (report.usb.empty()) {
        os << "  (none)\n";
    } else {
        for (const auto& d : report.usb) os << "  " << d.path << " — " << d.detail << "\n";
    }

#ifdef __APPLE__
    if (!report.guidance.empty()) os << "\nGuidance:\n" << report.guidance << "\n";
    else os << "\nStatus: healthy — gamepad surfaced.\n";
    return os.str();
#endif
    os << "Xbox DJ dongle 1a34:f517: " << (report.dongle_present ? "PRESENT" : "not found") << "\n";
    os << "Idle mode suspected:     " << (report.idle_mode ? "YES" : "no") << "\n";
    os << "udev rule installed:     " << (report.udev_rule_present ? "yes" : "NO") << "\n";

    if (!report.guidance.empty()) {
        os << "\nGuidance:\n" << report.guidance << "\n";
    } else if (report.dongle_present && !report.gamepads.empty()) {
        os << "\nStatus: healthy — dongle detected and gamepad surfaced.\n";
    }
    return os.str();
}

} // namespace xboxdj
