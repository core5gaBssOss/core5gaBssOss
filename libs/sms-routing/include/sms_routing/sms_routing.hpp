#pragma once

// ADR-1106: what the SMS router, the IP-SM-GW and the SMS centre have in common. TS 29.577 V19.4.0
// has the same service twice, Nrouter_SMService and Nipsmgw_SMService: RoutingInfo from the UDM
// (PUT mt-sm-infos/{gpsi}) and MtForwardSm from the SMS-GMSC (POST mt-sm-infos/{gpsi}/sendsms).

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <utility>
#include <vector>

#include "sms_core/sms.hpp"

namespace sms_routing {

using sms_core::Bytes;
using Clock = std::chrono::steady_clock;
using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
    const sbi_core::http2::ClientRequest&)>;

// Where a service is, as the NRF tells (Nnrf_NFDiscovery). An answer is kept for `keep`.
class Finder {
public:
    Finder(Send send, std::string nrf_base, std::string requester, std::chrono::seconds keep)
        : send_(std::move(send)), nrf_base_(std::move(nrf_base)), requester_(std::move(requester)),
          keep_(keep) {}

    // The apiRoot of `service` at an NF of `nf_type`; only at `instance` unless that is empty.
    std::optional<std::string>
    root(const std::string& nf_type, const std::string& service, const std::string& instance = {});

private:
    static constexpr std::size_t kMost = 1000;
    struct Known {
        std::string root;
        Clock::time_point until;
    };
    Send send_;
    std::string nrf_base_;
    std::string requester_;
    std::chrono::seconds keep_;
    std::mutex mutex_;
    std::map<std::string, Known> known_;
};

struct Route {
    std::string supi;
    std::vector<std::string> smsfs; // NF instances, 3GPP access first
};

// The user's routing information from the UDM, by GPSI. It comes before every SMS, so it is in
// memory only and ends after `keep`.
class Routes {
public:
    Routes(std::size_t most, std::chrono::seconds keep) : most_(most), keep_(keep) {}
    enum class Put { Created, Updated, Full };
    Put put(const std::string& gpsi, Route route, Clock::time_point now = Clock::now());
    std::optional<Route> get(const std::string& gpsi, Clock::time_point now = Clock::now());
    void sweep(Clock::time_point now = Clock::now());
    std::size_t size() const;

private:
    struct Entry {
        Route route;
        Clock::time_point until;
    };
    std::size_t most_;
    std::chrono::seconds keep_;
    mutable std::mutex mutex_;
    std::map<std::string, Entry> entries_;
};

// The route in a CreateRoutingData, or the answer that refuses it.
tl::expected<Route, sbi_core::http2::Response> read_route(const sbi_core::http2::Request& req);

// The SMS of a sendsms request: the octets and, decoded, CP-DATA with an RP-DATA (network to MS).
struct MtSms {
    Bytes payload;
    sms_core::CpMessage cp;
    sms_core::RpMessage rp;
};
// Or 400 SMS_PAYLOAD_MISSING / SMS_PAYLOAD_ERROR.
tl::expected<MtSms, sbi_core::http2::Response> read_sms(const sbi_core::http2::Request& req);

// An SMS in multipart/related: SmsData or SmsDeliveryData and application/vnd.3gpp.sms.
sbi_core::http2::ClientRequest sms_request(std::string url, const Bytes& payload);
sbi_core::http2::Response sms_answer(const Bytes& payload);
// The SMS payload of a 200.
tl::expected<Bytes, std::string> read_report(const sbi_core::http2::ClientResponse& resp);

// What became of an SMS: the phone's report (CP-DATA with an RP-ACK or RP-ERROR), or why not.
struct NotDelivered {
    int status = 504;
    std::string cause; // empty: TS 29.500 has none for it, as with a phone that does not answer
};
using Outcome = tl::expected<Bytes, NotDelivered>;
bool acknowledged(const Outcome& outcome); // the phone took it: RP-ACK

// Nsmsf_SMService_MtForwardSm at the SMSFs of the route, one after the other, until one of them has
// the phone's report.
Outcome forward_to_smsf(const Send& send,
                        Finder& finder,
                        const Route& route,
                        const Bytes& payload,
                        std::chrono::milliseconds answer_time);

// The answer to sendsms. It names no SMSF and no subscriber.
sbi_core::http2::Response answer(const Outcome& outcome);

} // namespace sms_routing
