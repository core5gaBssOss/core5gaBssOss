#pragma once

// ADR-1102: a company's card (rich call data: name, logo, job title) on the calls of its numbers.
// Nimsas_ImsParameterProvision, TS 29.175 V19.7.0 5.6 and 6.5
// (TS29175_Nimsas_ImsParameterProvision.yaml, specs/5G_APIs-REL-19):
//   {apiRoot}/nimsas-ipp/v1  PUT, DELETE /{imsUeId}/ims-pp-data-store/{afInstanceId}
// The cards are repository data of the HSS (Nhss_imsSDM, TS 29.562); TS 23.228 V19.8.0 Annex AF,
// TS 24.229 V19.7.0 5.7.1.28 and RFC 9796 say how a call carries one.
//
// DISCLOSED: a card is not signed (RFC 9795), and an RCD server is not asked: TS 23.228 AF.2.2.2
// leaves that interface open, so a server address is refused. What a card says is not checked
// against a register of companies.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <tl/expected.hpp>

namespace imsas {

// The Call-Info value for an ImsPpDataEntry, or why there can be none.
tl::expected<std::string, std::string> call_info_of(const nlohmann::json& entry);

class CallerCards {
public:
    using Clock = std::chrono::steady_clock;
    using Send = std::function<std::optional<sbi_core::http2::ClientResponse>(
        const std::string& method, const std::string& url, const std::string& body)>;
    using Later = std::function<bool(std::function<void()>)>; // false: no room
    struct Settings {
        std::string hss_base;
        std::string self_base;
        std::chrono::seconds refresh{300}; // a card older than this is read again
        std::size_t most = 100'000;        // users whose card is known here
        bool keep_callers = false;         // a card that the phone or PBX sent goes on
    };
    CallerCards(Settings settings, Send send, Later later, std::function<Clock::time_point()> now);

    sbi_core::http2::Response
    put(const std::string& ims_ue_id, const std::string& af, const nlohmann::json& entry);
    sbi_core::http2::Response remove(const std::string& ims_ue_id, const std::string& af);

    // Reads the card of `impu` at the HSS: when the user registers.
    void read(const std::string& impu);
    // An INVITE or MESSAGE that one of our users starts gets the user's card. It never waits for
    // the HSS: what is known goes on the call, and is read again for the next one if it is old.
    void apply(resip::SipMessage& request);

private:
    struct Stored {
        std::int64_t sequence = -1;                       // -1: nothing yet
        nlohmann::json entries = nlohmann::json::array(); // {"afInstanceId", "data"}, newest last
    };
    struct Known {
        std::string call_info; // empty: no card
        Clock::time_point read;
    };
    // Changes what the HSS has; `change` gives false when there is nothing to do.
    std::optional<sbi_core::http2::Response>
    change(const std::string& ims_ue_id,
           const std::function<bool(nlohmann::json& entries)>& change);
    tl::expected<Stored, sbi_core::http2::Response> stored(const std::string& ims_ue_id);
    void know(const std::string& ims_ue_id, const nlohmann::json& entries);

    const Settings settings_;
    const Send send_;
    const Later later_;
    const std::function<Clock::time_point()> now_;
    std::mutex mutex_;
    std::map<std::string, Known> known_; // by public identity
};

// `cards` must outlive the server.
void add_card_routes(sbi_core::http2::Server& server, CallerCards& cards);

} // namespace imsas
