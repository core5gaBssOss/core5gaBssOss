#pragma once

#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "ike_core/crypto.hpp"
#include "ike_core/eap5g.hpp"
#include "non3gpp_gateway/ipsec.hpp"
#include "non3gpp_gateway/n2_messages.hpp"
#include "non3gpp_gateway/radius.hpp"
#include "non3gpp_gateway/user_plane.hpp"

// What an N3IWF and a TNGF do, without sockets: TS 23.502 V19.0.0 4.12 and 4.12a, TS 24.502
// V19.4.0 clause 7. One thread calls it.
namespace non3gpp {

using Clock = std::chrono::steady_clock;

struct Peer { // host order
    std::uint32_t ip = 0;
    std::uint16_t port = 0;
    std::uint16_t local_port = 0; // 500, or 4500 where a marker stands in front of IKE
    bool operator==(const Peer&) const = default;
};

class Network {
public:
    virtual ~Network() = default;
    virtual void send_ike(const Peer& to, const Bytes& message) = 0;
    virtual bool send_n2(const Bytes& message) = 0;
    virtual void send_nas(int connection, const Bytes& data) = 0;
    virtual void close_nas(int connection) = 0;
    virtual void send_radius(std::uint32_t ip, std::uint16_t port, const Bytes& message) = 0;
};

struct Settings {
    Node node;
    ike::Policy ike, esp;
    std::string identity;            // IDr: an IPv4 address or a name
    std::uint32_t outer_address = 0; // of IKE and ESP
    std::uint16_t nat_port = 4500;
    std::uint32_t n3_address = 0;
    InnerNetwork inner{"10.0.0.0/24"};
    // TS 24.502 7.5.2 wants selectors for all packets in a child SA of the user plane. True: only
    // the two inner addresses, for phones that cannot take a range (free5GC's N3IWUE).
    bool narrow_selectors = false;
    std::uint16_t nas_port = 20000;
    std::size_t max_phones = 10000;
    std::size_t cookie_threshold = 100; // half-open IKE SAs from where a cookie is asked for
    std::chrono::milliseconds retransmit{1000};
    unsigned retransmissions = 5;
    std::chrono::seconds establishment{30}; // from the first message to the signalling SA
    std::chrono::seconds liveness{60};
    std::map<std::uint32_t, std::string> access_points; // RADIUS client -> shared secret
};

struct Counters {
    std::uint64_t registrations_started = 0, connected = 0, refused = 0, lost = 0,
                  sessions_failed = 0, ike_dropped = 0, radius_dropped = 0;
};

class Gateway {
public:
    Gateway(Settings settings,
            const ike::Identity* identity, // the certificate of an N3IWF
            Network& network,
            Ipsec& ipsec,
            UserPlane& user_plane);
    ~Gateway();
    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;

    void n2_connected(); // sends the NG Setup Request
    void n2_lost();      // every phone goes: the AMF has let its contexts go as well
    void n2_message(const Bytes& message);
    void ike_message(const Peer& from, ike::View datagram);
    void radius_message(std::uint32_t ip, std::uint16_t port, ike::View datagram);
    // False: the connection is not from a phone that has its signalling SA.
    bool nas_opened(int connection, std::uint32_t phone_address);
    void nas_data(int connection, ike::View data);
    void nas_closed(int connection);
    void tick();
    // Takes the limits, times, selectors and access points of `next`; the rest needs a restart. A
    // login through an access point that is gone gets no answer any more.
    void follow(const Settings& next);

    void set_clock(std::function<Clock::time_point()> clock) { clock_ = std::move(clock); }
    bool ready() const { return ready_; }
    const AmfInfo& amf() const { return amf_; }
    std::size_t phones() const { return phones_.size(); }
    std::size_t sessions() const { return teids_.size(); }
    const Counters& counters() const { return counters_; }
    void stop(); // tells every phone and the AMF

private:
    struct Phone;
    struct IkeSa;
    struct Session;
    struct Job;
    using Answer = std::function<void(const std::vector<ike::Payload>*)>; // nullptr: no answer

    // IKE
    void sa_init(const Peer& from, const ike::Message& message, ike::View datagram);
    void auth_request(IkeSa& sa, std::uint32_t id, const std::vector<ike::Payload>& payloads);
    void first_auth(IkeSa& sa, std::uint32_t id, const std::vector<ike::Payload>& payloads);
    void final_auth(IkeSa& sa,
                    std::uint32_t id,
                    const std::vector<ike::Payload>& payloads,
                    std::uint8_t method,
                    const Bytes& value);
    void take_offers(IkeSa& sa, const std::vector<ike::Payload>& payloads);
    void informational(IkeSa& sa, std::uint32_t id, const std::vector<ike::Payload>& payloads);
    void respond(IkeSa& sa,
                 std::uint8_t exchange,
                 std::uint32_t id,
                 const std::vector<ike::Payload>& payloads);
    void refuse(IkeSa& sa, std::uint32_t id, std::uint16_t notify); // and forgets the SA
    void request(IkeSa& sa, std::uint8_t exchange, std::vector<ike::Payload> payloads, Answer done);
    void send_next(IkeSa& sa);
    void transmit(IkeSa& sa, const Bytes& message);
    ike::Bytes cookie(const Peer& from, std::uint64_t spi, ike::View nonce) const;
    ike::Payload identity_payload() const;
    void drop(IkeSa& sa); // without a word
    void delete_sa(IkeSa& sa, std::function<void()> done);

    // EAP-5G, the same over IKE and over RADIUS
    void eap_5g(Phone& phone, const ike::eap::FiveG& message);
    void send_eap(Phone& phone, const Bytes& packet);
    void nas_to_phone(Phone& phone, const Bytes& nas);
    Phone* new_phone();

    // N2
    void context_setup(Phone& phone, Downlink& message);
    void set_up(Phone& phone, const SessionRequest& request, std::shared_ptr<Job> job);
    void modify(Phone& phone, const SessionRequest& request, std::shared_ptr<Job> job);
    void release_sessions(Phone& phone, const std::vector<std::uint8_t>& ids);
    void answer(const Job& job);
    void signalling_ready(Phone& phone);
    void lost(Phone& phone, long cause);
    void remove(Phone& phone);
    void remove_session(Phone& phone, std::uint8_t id);
    void finish_release(Phone& phone);
    Phone* find(std::uint32_t ran_id);
    Location location(const Phone& phone) const;
    std::uint32_t new_spi();
    ike::Payload qos(const Session& session, bool default_sa) const;

    Settings settings_;
    const ike::Identity* identity_;
    Network& network_;
    Ipsec& ipsec_;
    UserPlane& user_plane_;
    std::function<Clock::time_point()> clock_ = [] { return Clock::now(); };
    ike::Secret cookie_secret_;
    bool ready_ = false;
    AmfInfo amf_;
    Counters counters_;

    std::unordered_map<std::uint32_t, std::unique_ptr<Phone>> phones_;        // by RAN UE NGAP ID
    std::unordered_map<std::uint64_t, std::unique_ptr<IkeSa>> sas_;           // by our SPI
    std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint64_t> starts_; // peer's SPI, address
    std::unordered_map<std::uint32_t, std::uint32_t> inner_;                  // address -> phone
    std::unordered_map<int, std::uint32_t> connections_;
    std::map<Bytes, std::uint32_t> radius_states_;
    std::unordered_set<std::uint32_t> spis_, teids_;
    std::uint32_t next_ran_id_ = 1, next_inner_ = 0, next_reqid_ = 1;
};

// The 5GS mobile identity of TS 24.501 9.11.3.4 as a NAI, TS 23.003 28.7.3 and 28.7.8. Empty when
// it is neither a SUCI nor a 5G-GUTI. With a 5G-GUTI only the name in front of the "@".
std::string identity_nai(ike::View identity);

} // namespace non3gpp
