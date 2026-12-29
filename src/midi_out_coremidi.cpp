// macOS backend of MidiOut: a CoreMIDI virtual source and destination named
// "Xbox DJ MIDI". Mixxx pairs them by name into one device with input and output.
#include "midi_out.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>

#include <utility>

namespace xboxdj {

namespace {

std::string endpoint_name(MIDIEndpointRef ep) {
    CFStringRef s = nullptr;
    if (MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &s) != noErr || s == nullptr)
        return {};
    char buf[256] = {};
    CFStringGetCString(s, buf, sizeof(buf), kCFStringEncodingUTF8);
    CFRelease(s);
    return buf;
}

} // namespace

MidiOut::~MidiOut() { close(); }

bool MidiOut::open(std::string& err) {
    if (source_ != 0) return true;

    MIDIClientRef client = 0;
    OSStatus rc = MIDIClientCreate(CFSTR("Xbox DJ MIDI"), nullptr, nullptr, &client);
    if (rc != noErr) {
        err = "MIDIClientCreate: OSStatus " + std::to_string(rc);
        return false;
    }
    midi_client_ = client;

    MIDIEndpointRef source = 0;
    rc = MIDISourceCreateWithProtocol(client, CFSTR("Xbox DJ MIDI"), kMIDIProtocol_1_0, &source);
    if (rc != noErr) {
        err = "MIDISourceCreateWithProtocol: OSStatus " + std::to_string(rc);
        close();
        return false;
    }
    source_ = source;

    // Mixxx reports the live 4-deck skin state here (channel 2, CC 126). The
    // callback runs on a CoreMIDI thread, so it only stores an atomic.
    std::atomic<int>* feedback = &four_deck_feedback_;
    MIDIEndpointRef destination = 0;
    rc = MIDIDestinationCreateWithProtocol(
        client, CFSTR("Xbox DJ MIDI"), kMIDIProtocol_1_0, &destination,
        ^(const MIDIEventList* list, void*) {
            const MIDIEventPacket* packet = &list->packet[0];
            for (UInt32 p = 0; p < list->numPackets; ++p) {
                for (UInt32 w = 0; w < packet->wordCount; ++w) {
                    const UInt32 word = packet->words[w];
                    // MIDI 1.0 channel voice, any group: B2 7E vv
                    if ((word >> 28) == 0x2u && ((word >> 16) & 0xFF) == 0xB2u &&
                        ((word >> 8) & 0x7F) == 126u)
                        feedback->store((word & 0x7F) >= 64 ? 1 : 0);
                }
                packet = MIDIEventPacketNext(packet);
            }
        });
    if (rc != noErr) {
        err = "MIDIDestinationCreateWithProtocol: OSStatus " + std::to_string(rc);
        close();
        return false;
    }
    destination_ = destination;
    client_ = 0;
    port_ = 0;
    err.clear();
    return true;
}

void MidiOut::close() {
    if (destination_ != 0) MIDIEndpointDispose(destination_);
    destination_ = 0;
    if (source_ != 0) MIDIEndpointDispose(source_);
    if (midi_client_ != 0) MIDIClientDispose(midi_client_);
    source_ = 0;
    midi_client_ = 0;
    client_ = -1;
    port_ = -1;
}

// `event_type` is the MIDI status nibble here (0x80, 0x90, 0xB0).
void MidiOut::emit(std::uint8_t event_type, std::uint8_t channel, std::uint8_t a, std::uint8_t b) {
    if (source_ == 0) return;

    // Universal MIDI Packet, MIDI 1.0 channel voice (message type 2), group 0.
    const UInt32 word = (0x2u << 28) |
                        (static_cast<UInt32>(event_type | (channel & 0x0F)) << 16) |
                        (static_cast<UInt32>(a & 0x7F) << 8) |
                        static_cast<UInt32>(b & 0x7F);
    MIDIEventList list;
    MIDIEventPacket* packet = MIDIEventListInit(&list, kMIDIProtocol_1_0);
    packet = MIDIEventListAdd(&list, sizeof(list), packet, 0 /* now */, 1, &word);
    if (packet == nullptr || MIDIReceivedEventList(source_, &list) != noErr) {
        ++send_errors_;
        return;
    }
    ++events_sent_;
}

void MidiOut::send_note_on(std::uint8_t channel, std::uint8_t note, std::uint8_t velocity) {
    emit(0x90, channel, note, velocity);
}

void MidiOut::send_note_off(std::uint8_t channel, std::uint8_t note, std::uint8_t velocity) {
    emit(0x80, channel, note, velocity);
}

void MidiOut::send_cc(std::uint8_t channel, std::uint8_t cc, std::uint8_t value) {
    emit(0xB0, channel, cc, value);
}

bool MidiOut::poll_four_deck_feedback(bool& four_deck_out) {
    const int value = four_deck_feedback_.exchange(-1);
    if (value < 0) return false;
    four_deck_out = value != 0;
    return true;
}

int MidiOut::subscriber_count() const { return 0; }

int MidiOut::count_subscribers(int, int) { return 0; }

std::vector<SeqPortInfo> MidiOut::list_ports() {
    std::vector<SeqPortInfo> out;
    const ItemCount n = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < n; ++i) {
        SeqPortInfo info;
        info.client = 0;
        info.port = static_cast<int>(i);
        info.name = endpoint_name(MIDIGetSource(i));
        info.readable = true;
        out.push_back(std::move(info));
    }
    return out;
}

} // namespace xboxdj
