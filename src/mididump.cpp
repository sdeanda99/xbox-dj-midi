// macOS stand-in for `aseqdump`: connects to the "Xbox DJ MIDI" source (waiting
// for it to appear) and prints every message in aseqdump's wording, so
// scripts/verify_e2e.py parses both the same way.
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <unistd.h>

namespace {

volatile std::sig_atomic_t g_stop = 0;
void on_signal(int) { g_stop = 1; }

MIDIEndpointRef find_source(const char* wanted) {
    const ItemCount n = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < n; ++i) {
        const MIDIEndpointRef ep = MIDIGetSource(i);
        CFStringRef s = nullptr;
        if (MIDIObjectGetStringProperty(ep, kMIDIPropertyName, &s) != noErr || s == nullptr) continue;
        char buf[256] = {};
        CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8);
        CFRelease(s);
        if (std::strcmp(buf, wanted) == 0) return ep;
    }
    return 0;
}

void print_word(UInt32 w) {
    if ((w >> 28) != 0x2) return;
    const unsigned status = (w >> 16) & 0xF0, ch = (w >> 16) & 0x0F;
    const unsigned a = (w >> 8) & 0x7F, b = w & 0x7F;
    if (status == 0x90) std::printf("Note on %u, note %u, velocity %u\n", ch, a, b);
    else if (status == 0x80) std::printf("Note off %u, note %u, velocity %u\n", ch, a, b);
    else if (status == 0xB0) std::printf("Control change %u, controller %u, value %u\n", ch, a, b);
    std::fflush(stdout);
}

} // namespace

int main() {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    MIDIClientRef client = 0;
    if (MIDIClientCreate(CFSTR("xbox-dj-mididump"), nullptr, nullptr, &client) != noErr) return 1;

    MIDIPortRef port = 0;
    const OSStatus rc = MIDIInputPortCreateWithProtocol(
        client, CFSTR("in"), kMIDIProtocol_1_0, &port, ^(const MIDIEventList* list, void*) {
          const MIDIEventPacket* p = &list->packet[0];
          for (UInt32 i = 0; i < list->numPackets; ++i) {
              for (UInt32 w = 0; w < p->wordCount; ++w) print_word(p->words[w]);
              p = MIDIEventPacketNext(p);
          }
        });
    if (rc != noErr) return 1;

    MIDIEndpointRef connected = 0;
    while (!g_stop) {
        // Running the loop lets CoreMIDI learn about newly created sources.
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
        if (connected != 0) continue;
        const MIDIEndpointRef src = find_source("Xbox DJ MIDI");
        if (src != 0 && MIDIPortConnectSource(port, src, nullptr) == noErr) {
            connected = src;
            std::fprintf(stderr, "connected to Xbox DJ MIDI\n");
        }
    }
    MIDIClientDispose(client);
    return 0;
}
