// ALSA Sequencer MIDI output/feedback: client + port named "Xbox DJ MIDI".
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct _snd_seq; // opaque
typedef struct _snd_seq snd_seq_t;

namespace xboxdj {

struct SeqPortInfo {
    int client = -1;
    int port = -1;
    std::string name;
    bool readable = false; // port can be subscribed for reading (SND_SEQ_PORT_CAP_SUBS_READ)
};

struct MixxxFeedback {
    bool has_four_deck = false;
    bool four_deck = false;
    bool has_playing_mask = false;
    std::uint8_t playing_mask = 0; // bit 0..3 = Deck 1..4 playing
};

class MidiOut {
public:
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

    // Non-blocking drain of incoming ALSA events looking for Mixxx live
    // feedback on channel 2: CC 126 / 0x7E (show_4decks) and CC 125 / 0x7D
    // (4-bit playing deck bitmask, bit 0..3 = Deck 1..4).
    // Returns true if at least one matching event was received.
    bool poll_mixxx_feedback(MixxxFeedback& out);

    // Thin wrapper over poll_mixxx_feedback() for 4-deck feedback only.
    bool poll_four_deck_feedback(bool& four_deck_out);

    // Number of ports currently subscribed to read from our output port.
    int subscriber_count() const;
    // Same, for an arbitrary port (opens a transient handle; used by --check-device).
    static int count_subscribers(int client, int port);

    // Enumerates all sequencer ports system-wide (transient handle).
    static std::vector<SeqPortInfo> list_ports();

    int client_id() const { return client_; }
    int port_id() const { return port_; }
    bool is_open() const { return seq_ != nullptr; }

    std::uint64_t events_sent() const { return events_sent_; }
    std::uint64_t send_errors() const { return send_errors_; }

private:
    void emit(std::uint8_t event_type, std::uint8_t channel, std::uint8_t a, std::uint8_t b);

    snd_seq_t* seq_ = nullptr;
    int client_ = -1;
    int port_ = -1;
    std::uint64_t events_sent_ = 0;
    std::uint64_t send_errors_ = 0;
};

} // namespace xboxdj
