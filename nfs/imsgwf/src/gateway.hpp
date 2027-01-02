#pragma once

// ADR-0841: the IMS-GWF, a SIP application server on ISC (TS 23.218, TS 24.229 5.7) that charges
// IMS calls online over Diameter Ro: session charging with unit reservation, TS 32.260 V19.3.0
// 5.3.2.2.1.3 (successful session, release by BYE) and 5.3.2.3 (service termination), with the
// triggers of table 5.3.1.1. It acts as a proxy: the dialog passes through, Record-Routed.
//
//   * Initial INVITE of the charged side: Reserve Units Request[Initial] (CCR-I) before it goes on.
//     Units granted: forwarded; refused (any result but success or 4011
//     CREDIT_CONTROL_NOT_APPLICABLE): 403 Forbidden, the answer of 5.3.2.3.2 A ("understood the
//     request but is refusing to fulfil it ... should not be repeated", RFC 3261 21.4.4). 4011: the
//     call goes on uncharged.
//   * Seconds count from the 2xx to the INVITE. `reauthorise_before` seconds before a grant is
//   used,
//     Reserve Units Request[Update] (CCR-U, expiration of quota) reports the seconds since the last
//     report and asks for more.
//   * A refused update, or a grant with Final-Unit-Indication, lets the call run to the end of what
//     was granted; then the IMS-GWF releases it (5.3.2.3.2 B): BYE to both parties with a Reason,
//     and Reserve Units Request[Terminate] (CCR-T).
//   * BYE from either party: forwarded, CCR-T with the seconds since the last report. A final
//     answer of 300 or more to the INVITE (CANCEL included): CCR-T with nothing used.
//   * No answer from the CHF or no IMSI for the user: failure handling, `continue_uncharged`
//     (RFC 4006 CCFH CONTINUE) lets the call go on uncharged; otherwise 403 (TERMINATE, the RFC
//     4006 default).
//
// DISCLOSED, not built: ECUR/IEC for MESSAGE, SUBSCRIBE and other requests (they pass uncharged);
// CCR-U on the 2xx and on re-INVITE/UPDATE (optional triggers of table 5.3.1.1); announcements
// (TS 32.281); tariff information (TS 29.658); a call whose caller is not the served user of an
// originating iFC is charged only if `charge_terminating` is set, as TERMINATING_ROLE; a call in
// progress when the IMS-GWF restarts is no longer charged (no CCR-T: the CHF's session times out).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

#include "identities.hpp"
#include "ims_sip/dialog.hpp"
#include "ims_sip/relay.hpp"
#include "mns_core/live.hpp"
#include "ro_client.hpp"

namespace imsgwf {

class GatewaySip {
public:
    using Message = std::unique_ptr<resip::SipMessage>;
    virtual ~GatewaySip() = default;
    virtual void send(Message message) = 0; // by its Route or Request-URI, or a response
    virtual void cancel(const resip::Data& branch, const resip::Tokens* reasons) = 0;
};

struct GatewayConfig {
    std::string route_uri;         // where this AS receives SIP
    std::string diameter_identity; // its Origin-Host, the start of each Session-Id
    std::uint32_t rating_group = 0;
    std::uint32_t requested_seconds = 300; // asked for in each CCR-I and CCR-U
    std::chrono::seconds reauthorise_before{5};
    bool charge_terminating = false;
    bool continue_uncharged = false;
    std::size_t max_calls = 100'000;
    std::size_t max_transactions = 100'000;
};

struct Counts { // what main() reports as metrics
    std::size_t refused = 0;
    std::size_t released = 0;
    std::size_t uncharged = 0;
};

class Gateway {
public:
    using Message = GatewaySip::Message;
    using Clock = ims_sip::Relay::Clock;

    Gateway(GatewayConfig config,
            Ro& ro,
            Identities& identities,
            GatewaySip& sip,
            ims_sip::Relay::Now now = Clock::now);

    // From the S-CSCF. Waits for the HSS and the CHF on an initial INVITE: call it on a worker.
    void request(Message message);
    bool response(const resip::SipMessage& response); // false: not to a request sent here
    void tick();                                      // about once a second: updates and releases
    // For calls from now on, and for the next units of those under way. The SIP URI, the Diameter
    // identity and max_transactions stay.
    void set(GatewayConfig config);
    std::size_t calls() const;
    Counts counts() const;

private:
    struct Call {
        ChargingRequest charging; // the fields every CCR of the session repeats
        ims_sip::Dialog dialog;
        std::optional<Clock::time_point> reported_at; // seconds count from here; set at the 2xx
        std::uint32_t granted_s = 0;
        std::uint32_t validity_s = 0; // 0 = the units are valid until they are used
        bool last_units = false;      // no more after these: release when they are used
        bool updating = false;        // a CCR-U is out
        bool over = false;            // CCR-T sent
    };
    using Way = ims_sip::Relay::Way;
    using Work = std::function<void()>; // Ro and BYEs, done outside the lock

    void initial_invite(Message message, std::unique_lock<std::mutex>& lock);
    void in_dialog(Message message, const std::string& token);
    void forward(Message message, Way way);
    Way plain_way();
    void respond(const resip::SipMessage& request, int code);
    std::optional<std::string> take_own_route(resip::SipMessage& m) const;
    resip::NameAddr own_route(const std::string& token) const;
    Work terminate(const std::string& token, std::uint32_t used_s);
    void update(const std::string& token);
    std::uint32_t seconds_since(Clock::time_point from) const;
    void finish(std::unique_lock<std::mutex>& lock);

    mns::Live<GatewayConfig> config_;
    Ro& ro_;
    Identities& identities_;
    GatewaySip& sip_;
    ims_sip::Relay::Now now_;
    resip::Uri own_;

    mutable std::mutex mutex_;
    ims_sip::Relay relay_;
    std::map<std::string, Call> calls_;   // by the user part of our Record-Route entry
    std::map<resip::Data, bool> waiting_; // INVITEs waiting for the CHF: cancelled meanwhile?
    std::vector<Work> deferred_;          // filled under the lock, run after it
    Counts counts_;
    Clock::time_point next_sweep_;
};

} // namespace imsgwf
