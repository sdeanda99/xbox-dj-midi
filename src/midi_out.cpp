#include "midi_out.hpp"

#include <alsa/asoundlib.h>
#include <poll.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace xboxdj {

namespace {

constexpr const char* kClientName = "Xbox DJ MIDI";
constexpr unsigned kPortCaps = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ |
                               SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
constexpr unsigned kPortType = SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION;

// alsa-lib 1.2.x containers. Verified on this box: snd_seq_*_malloc works,
// but per project notes it has been observed to leave the pointer NULL, so
// fall back to aligned_alloc(64, snd_seq_*_sizeof()) + memset(0).
struct PortInfoBox {
    snd_seq_port_info_t* p = nullptr;
    bool lib_owned = false;

    bool open() {
        if (snd_seq_port_info_malloc(&p) == 0 && p != nullptr) {
            lib_owned = true;
            return true;
        }
        p = nullptr;
        lib_owned = false;
        void* raw = std::aligned_alloc(64, snd_seq_port_info_sizeof());
        if (raw == nullptr) return false;
        std::memset(raw, 0, snd_seq_port_info_sizeof());
        p = static_cast<snd_seq_port_info_t*>(raw);
        return true;
    }
    void reset() {
        if (p == nullptr) return;
        if (lib_owned) snd_seq_port_info_free(p);
        else std::free(p);
        p = nullptr;
        lib_owned = false;
    }
    PortInfoBox() = default;
    ~PortInfoBox() { reset(); }
    PortInfoBox(const PortInfoBox&) = delete;
    PortInfoBox& operator=(const PortInfoBox&) = delete;
};

struct QuerySubsBox {
    snd_seq_query_subscribe_t* p = nullptr;
    bool lib_owned = false;

    bool open() {
        if (snd_seq_query_subscribe_malloc(&p) == 0 && p != nullptr) {
            lib_owned = true;
            return true;
        }
        p = nullptr;
        lib_owned = false;
        void* raw = std::aligned_alloc(64, snd_seq_query_subscribe_sizeof());
        if (raw == nullptr) return false;
        std::memset(raw, 0, snd_seq_query_subscribe_sizeof());
        p = static_cast<snd_seq_query_subscribe_t*>(raw);
        return true;
    }
    void reset() {
        if (p == nullptr) return;
        if (lib_owned) snd_seq_query_subscribe_free(p);
        else std::free(p);
        p = nullptr;
        lib_owned = false;
    }
    QuerySubsBox() = default;
    ~QuerySubsBox() { reset(); }
    QuerySubsBox(const QuerySubsBox&) = delete;
    QuerySubsBox& operator=(const QuerySubsBox&) = delete;
};

} // namespace

MidiOut::~MidiOut() { close(); }

bool MidiOut::open(std::string& err) {
    if (seq_ != nullptr) return true;

    int rc = snd_seq_open(&seq_, "default", SND_SEQ_OPEN_DUPLEX, 0);
    if (rc < 0 || seq_ == nullptr) {
        err = std::string("snd_seq_open: ") + snd_strerror(rc);
        seq_ = nullptr;
        return false;
    }
    snd_seq_set_client_name(seq_, kClientName);
    client_ = snd_seq_client_id(seq_);
    if (client_ < 0) {
        err = "snd_seq_client_id failed";
        close();
        return false;
    }

    PortInfoBox pinfo;
    if (!pinfo.open()) {
        err = "cannot allocate snd_seq_port_info_t";
        close();
        return false;
    }
    snd_seq_port_info_set_client(pinfo.p, client_);
    snd_seq_port_info_set_port(pinfo.p, -1); // kernel assigns
    snd_seq_port_info_set_capability(pinfo.p, kPortCaps);
    snd_seq_port_info_set_type(pinfo.p, kPortType);
    snd_seq_port_info_set_name(pinfo.p, kClientName);
    rc = snd_seq_create_port(seq_, pinfo.p);
    if (rc < 0) {
        err = std::string("snd_seq_create_port: ") + snd_strerror(rc);
        close();
        return false;
    }
    port_ = snd_seq_port_info_get_port(pinfo.p);
    if (port_ < 0) {
        err = "snd_seq_port_info_get_port failed";
        close();
        return false;
    }
    err.clear();
    return true;
}

void MidiOut::close() {
    if (seq_ != nullptr) {
        snd_seq_close(seq_);
        seq_ = nullptr;
    }
    client_ = -1;
    port_ = -1;
}

void MidiOut::emit(std::uint8_t event_type, std::uint8_t channel, std::uint8_t a, std::uint8_t b) {
    if (seq_ == nullptr) return;

    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, port_);
    ev.source.client = static_cast<unsigned char>(client_);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    snd_seq_ev_set_fixed(&ev);
    ev.flags |= SND_SEQ_TIME_STAMP_REAL | SND_SEQ_TIME_MODE_ABS;

    if (event_type == SND_SEQ_EVENT_CONTROLLER) {
        ev.type = SND_SEQ_EVENT_CONTROLLER;
        ev.data.control.channel = channel;
        ev.data.control.param = a;
        ev.data.control.value = b;
    } else {
        ev.type = event_type; // SND_SEQ_EVENT_NOTEON / SND_SEQ_EVENT_NOTEOFF
        ev.data.note.channel = channel;
        ev.data.note.note = a;
        ev.data.note.velocity = b;
    }

    if (snd_seq_event_output(seq_, &ev) < 0) {
        ++send_errors_;
        return;
    }
    ++events_sent_;
    snd_seq_drain_output(seq_); // immediate delivery
}

void MidiOut::send_note_on(std::uint8_t channel, std::uint8_t note, std::uint8_t velocity) {
    emit(SND_SEQ_EVENT_NOTEON, channel, note, velocity);
}

void MidiOut::send_note_off(std::uint8_t channel, std::uint8_t note, std::uint8_t velocity) {
    emit(SND_SEQ_EVENT_NOTEOFF, channel, note, velocity);
}

void MidiOut::send_cc(std::uint8_t channel, std::uint8_t cc, std::uint8_t value) {
    emit(SND_SEQ_EVENT_CONTROLLER, channel, cc, value);
}

bool MidiOut::poll_mixxx_feedback(MixxxFeedback& out) {
    out = MixxxFeedback{};
    if (seq_ == nullptr) return false;
    for (;;) {
        if (snd_seq_event_input_pending(seq_, 0) <= 0) {
            const int npfds = snd_seq_poll_descriptors_count(seq_, POLLIN);
            if (npfds <= 0) break;
            struct pollfd stack_pfds[8];
            std::vector<struct pollfd> heap_pfds;
            struct pollfd* pfds = stack_pfds;
            if (npfds > 8) {
                heap_pfds.resize(static_cast<std::size_t>(npfds));
                pfds = heap_pfds.data();
            }
            snd_seq_poll_descriptors(seq_, pfds, static_cast<unsigned>(npfds), POLLIN);
            const int prc = ::poll(pfds, static_cast<nfds_t>(npfds), 0);
            if (prc <= 0) break;
            bool has_in = false;
            for (int i = 0; i < npfds; ++i) {
                if (pfds[i].revents & POLLIN) {
                    has_in = true;
                    break;
                }
            }
            if (!has_in) break;
            if (snd_seq_event_input_pending(seq_, 1) <= 0) break;
        }
        snd_seq_event_t* ev = nullptr;
        const int rc = snd_seq_event_input(seq_, &ev);
        if (rc == -EAGAIN || rc < 0 || ev == nullptr) break;
        if (ev->type == SND_SEQ_EVENT_CONTROLLER && ev->data.control.channel == 2) {
            if (ev->data.control.param == 126) {
                out.has_four_deck = true;
                out.four_deck = (ev->data.control.value >= 64);
            } else if (ev->data.control.param == 125) {
                out.has_playing_mask = true;
                out.playing_mask = static_cast<std::uint8_t>(ev->data.control.value & 0x0F);
            }
        }
    }
    return out.has_four_deck || out.has_playing_mask;
}

bool MidiOut::poll_four_deck_feedback(bool& four_deck_out) {
    MixxxFeedback fb;
    if (poll_mixxx_feedback(fb) && fb.has_four_deck) {
        four_deck_out = fb.four_deck;
        return true;
    }
    return false;
}

int MidiOut::subscriber_count() const {
    if (seq_ == nullptr || client_ < 0 || port_ < 0) return 0;
    return count_subscribers(client_, port_);
}

int MidiOut::count_subscribers(int client, int port) {
    snd_seq_t* seq = nullptr;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0 || seq == nullptr) return 0;

    QuerySubsBox qs;
    int result = 0;
    if (qs.open()) {
        snd_seq_addr_t root;
        root.client = static_cast<unsigned char>(client);
        root.port = static_cast<unsigned char>(port);
        snd_seq_query_subscribe_set_type(qs.p, SND_SEQ_QUERY_SUBS_READ);
        snd_seq_query_subscribe_set_root(qs.p, &root);
        snd_seq_query_subscribe_set_index(qs.p, 0);
        if (snd_seq_query_port_subscribers(seq, qs.p) >= 0) {
            result = snd_seq_query_subscribe_get_num_subs(qs.p);
        }
        qs.reset();
    }
    snd_seq_close(seq);
    return result;
}

std::vector<SeqPortInfo> MidiOut::list_ports() {
    std::vector<SeqPortInfo> out;
    snd_seq_t* seq = nullptr;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0 || seq == nullptr) return out;

    PortInfoBox pinfo;
    if (pinfo.open()) {
        // Enumerate clients, then each client's ports. Verified against
        // `aconnect -l` on this box: query_next_client needs client = -1,
        // and query_next_port needs the position seeded per client
        // (client = <c>, port = -1); success returns 0, end returns < 0.
        snd_seq_client_info_t* cinfo = nullptr;
        if (snd_seq_client_info_malloc(&cinfo) == 0 && cinfo != nullptr) {
            snd_seq_client_info_set_client(cinfo, -1);
            while (snd_seq_query_next_client(seq, cinfo) == 0) {
                const int client = snd_seq_client_info_get_client(cinfo);
                snd_seq_port_info_set_client(pinfo.p, client);
                snd_seq_port_info_set_port(pinfo.p, -1);
                while (snd_seq_query_next_port(seq, pinfo.p) == 0) {
                    SeqPortInfo info;
                    info.client = snd_seq_port_info_get_client(pinfo.p);
                    info.port = snd_seq_port_info_get_port(pinfo.p);
                    const char* name = snd_seq_port_info_get_name(pinfo.p);
                    info.name = name != nullptr ? name : "";
                    const unsigned caps = snd_seq_port_info_get_capability(pinfo.p);
                    info.readable = (caps & SND_SEQ_PORT_CAP_SUBS_READ) != 0;
                    out.push_back(std::move(info));
                }
            }
            snd_seq_client_info_free(cinfo);
        }
    }
    snd_seq_close(seq);
    return out;
}

} // namespace xboxdj
