#pragma once

// The MMSC's rules (ADR-0926): sending and fetching a multimedia message over MM1
// (OMA-TS-MMS_ENC-V1_3-20110913-A 6.1 and 6.3), each charged at the CHF as TS 32.270 V19.0.0 5.4
// has it:
//
//   MM submission  M-Send.req -> Charging Data Request [Event] (IEC) -> M-Send.conf
//   MM retrieval   GET -> ECUR [Initial], IEC [Event], or nothing (PEC) -> M-Retrieve.conf ->
//                  M-Acknowledge.ind -> ECUR [Termination] or PEC [Event]
//
// Nothing is stored for a recipient, and no content leaves, before the CHF agreed. The same
// M-Send.req sent again gets the first answer and is not charged again; so does a message that was
// paid and not acknowledged.
//
// Disclosed: the network's side of it is not complete.
//   - The recipient's phone gets no M-Notification.ind (a WAP push in an SMS). The location of a
//     message is {base}/{Message-ID}.
//   - Recipients are numbers of this network in international form: no e-mail (MM3), no other
//     network's MMSC (MM4), no short codes, no value added services (MM7).
//   - No delivery or read reports, forwarding, cancelling, MMBox, reply charging, or adaptation of
//     the content to the phone.
//   - What a client that never acknowledges has got is charged after `acknowledge_time` all the
//     same: the content left completely. MMS_ENC and TS 32.270 do not say what then.

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "charging.hpp"
#include "directory.hpp"
#include "event_charging/event_charging.hpp"
#include "mns_core/live.hpp"
#include "store.hpp"

namespace mmsc {

struct Rules {
    std::string message_id_domain;
    std::int64_t rating_group = 0;
    event_charging::Mode retrieval_mode = event_charging::Mode::Ecur;
    std::size_t max_recipients = 20;
    std::size_t max_content_octets = 300 * 1024;
    std::chrono::seconds default_validity{std::chrono::hours(72)};
    std::chrono::seconds max_validity{std::chrono::hours(24 * 7)};
    std::chrono::seconds acknowledge_time{60};
};

struct Answer {
    int status = 200; // of HTTP
    Bytes pdu;        // empty: no body
    // Called once: whether all of the answer was handed to the network.
    std::function<void(bool)> after;
};

class Service {
public:
    using Clock = std::chrono::system_clock;
    // `counted`: ("submission" | "retrieval", result) for the metrics.
    using Counted = std::function<void(const char*, const char*)>;

    Service(Rules rules,
            Store& store,
            Directory& directory,
            event_charging::Client& charging,
            Counted counted);

    // A PDU a phone sent by POST, and a GET of a message's location.
    Answer post(const std::string& address, const Bytes& octets);
    Answer get(const std::string& address, const std::string& target);

    // From the next message on.
    void set(Rules rules) { rules_.set(std::move(rules)); }

    // Ends the retrievals that nobody acknowledged in time.
    void sweep(Clock::time_point now);

private:
    // A message on its way to one recipient.
    struct Retrieval {
        Message message;
        std::string transaction;
        bool asking = true; // the CHF
        bool sent = false;
        int sending = 0;
        Clock::time_point since;
        event_charging::Ticket ticket;
    };
    using Key = std::pair<std::string, std::string>; // Message-ID, SUPI

    Answer submit(const Subscriber& from, const Pdu& request, const Bytes& octets);
    Answer acknowledge(const Subscriber& from, const Pdu& indication);
    Answer deliver(const Key& key, const Message& message, const std::string& transaction);
    void after_sending(const Key& key, bool sent);
    void close(Retrieval retrieval, Delivery delivery);

    mns::Live<Rules> rules_;
    Store& store_;
    Directory& directory_;
    event_charging::Client& charging_;
    Counted counted_;
    std::mutex mutex_;
    std::map<Key, Retrieval> open_;
};

} // namespace mmsc
