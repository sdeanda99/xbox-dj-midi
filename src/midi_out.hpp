// MIDI output and feedback named "Xbox DJ MIDI": an ALSA Sequencer port on
// Linux (midi_out.cpp), a CoreMIDI virtual source and destination on macOS
// (midi_out_coremidi.cpp).
#pragma once

#ifdef __APPLE__
#include <atomic>
#endif
#include <cstdint>
#include <string>
#include <vector>

#ifndef __APPLE__
struct _snd_seq; // opaque
typedef struct _snd_seq snd_seq_t;
#endif

namespace xboxdj {

struct SeqPortInfo {
    int client = -1;
    int port = -1;
    std::string name;
    bool readable = false; // port can be subscribed for reading (SND_SEQ_PORT_CAP_SUBS_READ)
};

class MidiOut {
public:
    // CoreMIDI does not report who is listening to a virtual source.
#ifdef __APPLE__
    static constexpr bool kKnowsSubscribers = false;
    static constexpr const char* kBackend = "CoreMIDI";
#else
    static constexpr bool kKnowsSubscribers = true;
    static constexpr const char* kBackend = "ALSA";
#endif
    MidiOut() = default;
    ~MidiOut();
    MidiOut(const MidiOut&) = delete;
    MidiOut& operator=(const MidiOut&) = delete;

    // Opens the sequencer client and the "Xbox DJ MIDI" output port.
    // On failure returns false and fills `err`.
    bool open(std::string& err);
    void close();

    void send_note_on(std::uint8_t channel, std::uint8_t note, std::uint8_t velocity);
    void send_note_off(std::uint8_t channel, std::uint8_t note, std::uint8_t velocity);
    void send_cc(std::uint8_t channel, std::uint8_t cc, std::uint8_t value);

    // Non-blocking drain of incoming MIDI events looking for Mixxx live
    // 4-deck feedback (channel 2, CC 126 / 0x7E: value >= 64 => 4-deck).
    // Returns true if at least one matching event was received.
    bool poll_four_deck_feedback(bool& four_deck_out);

    // Number of ports currently subscribed to read from our output port.
    int subscriber_count() const;
    // Same, for an arbitrary port (opens a transient handle; used by --check-device).
    static int count_subscribers(int client, int port);

    // Enumerates all sequencer ports system-wide (transient handle).
    static std::vector<SeqPortInfo> list_ports();

    int client_id() const { return client_; }
    int port_id() const { return port_; }
#ifdef __APPLE__
    bool is_open() const { return source_ != 0; }
#else
    bool is_open() const { return seq_ != nullptr; }
#endif

    std::uint64_t events_sent() const { return events_sent_; }
    std::uint64_t send_errors() const { return send_errors_; }

private:
    void emit(std::uint8_t event_type, std::uint8_t channel, std::uint8_t a, std::uint8_t b);

#ifdef __APPLE__
    std::uint32_t midi_client_ = 0; // MIDIClientRef
    std::uint32_t source_ = 0;      // MIDIEndpointRef
    std::uint32_t destination_ = 0; // MIDIEndpointRef Mixxx sends feedback to
    std::atomic<int> four_deck_feedback_{-1}; // -1 none pending, else 0 / 1
#else
    snd_seq_t* seq_ = nullptr;
#endif
    int client_ = -1;
    int port_ = -1;
    std::uint64_t events_sent_ = 0;
    std::uint64_t send_errors_ = 0;
};

} // namespace xboxdj
