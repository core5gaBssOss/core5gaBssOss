#pragma once

// ADR-1105: media descriptions that the network has of its own in a running call. TS 23.228 V19.8.0
// AG.2.1: an application of a company gets a data channel to one side of a call, or to both. Each
// side then has an SDP that is not that of the other side: this class puts our descriptions in what
// goes to a side, and takes them out of what comes from it (RFC 3264).
//
// Until the first description of its own it changes nothing.

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace imsas {

// The text before the first "m=" line, then one text for each.
struct Sections {
    std::string session;
    std::vector<std::string> media;
    std::string whole() const;
};
Sections sections_of(const std::string& sdp);

// What one side of a call has.
class SideSdp {
public:
    // From the other side to this one. `offer`: it is one; if not, it answers this side's offer.
    std::string to_side(const std::string& sdp, bool offer);
    // From this side to the other one. What it says of our descriptions stays here: see ours().
    std::string from_side(const std::string& sdp, bool offer);

    // For an offer of our own: what this side had last, with these descriptions. `text` has whole
    // lines, without "m=" of another one; nothing: the description ends (port 0). Nothing comes
    // out: this side has no SDP yet.
    std::optional<std::string>
    own_offer(const std::map<std::string, std::optional<std::string>>& changes);
    // The side answered, or refused: then everything is as before the offer.
    void own_answer(const std::string& sdp);
    void own_refused();

    // A passing offer was refused: as it was before, but for the versions that were used.
    void back_to(const SideSdp& before);

    // Ours that the side has closed since the last call.
    std::vector<std::string> closed();
    // What the side said of our description last; empty: nothing yet.
    std::string ours(const std::string& id) const;
    bool touched() const { return touched_; }
    const std::string& passing() const { return now_.passing; }

private:
    struct Slot {                           // one "m=" line of this side
        std::optional<std::size_t> passing; // which one of the other side's
        std::string own;                    // ID of ours
    };
    struct State {
        std::vector<Slot> slots;
        std::map<std::string, std::string> texts; // of ours, as they go out
        std::string passing;                      // the other side's SDP, as it last came
    };
    void heard(const std::string& id, const std::string& text, bool offer);
    std::string with_ours(const Sections& passing);
    std::string versioned(const std::string& sdp);

    State now_;
    std::optional<State> before_; // while an offer of our own is open
    std::map<std::string, std::string> answers_;
    std::vector<std::string> closed_;
    std::string last_sent_;
    bool touched_ = false;
};

// An "m=" description for data channels, TS 26.114 V19.3.0 6.2.10 and 6.2.13.
struct ChannelMedia {
    std::string ip;
    std::uint16_t port = 0;
    std::uint16_t sctp_port = 5000;
    std::vector<std::string> fingerprints; // "SHA-256 AB:.."
    std::string tls_id;
    std::string setup; // "actpass", "active", "passive"
    struct Stream {
        std::uint32_t id = 0;
        std::string subprotocol;
        bool ordered = true;
        std::optional<std::uint32_t> max_retry, max_time;
    };
    std::vector<Stream> streams;
    std::string application;  // a=3gpp-req-app; empty: a bootstrap data channel
    bool with_server = false; // the other end is an application of the network
};
std::string to_text(const ChannelMedia& media);

// The address of a description, its own "c=" line or that of the session. Empty: none.
std::string address_in(const std::string& media, const std::string& session);

} // namespace imsas
