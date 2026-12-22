#include "sms_charging.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/sbi_headers.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "TS26510_CommonData_grp.hpp" // ChargingDataRequest (TS32291_Nchf_ConvergedCharging.yaml)

namespace smsf {

using nlohmann::json;

namespace {

constexpr const char* kChargingData = "/nchf-convergedcharging/v3/chargingdata";

// The digits of an RP address: TON/NPI octet, then semi-octets, 0xF as filler.
std::string rp_address_digits(const sms_core::Bytes& address) {
    static constexpr std::string_view kDigits = "0123456789*#abc";
    std::string out;
    for (std::size_t i = 1; i < address.size(); ++i) {
        for (const int nibble : {address[i] & 0x0F, address[i] >> 4}) {
            if (nibble < 0x0F) {
                out.push_back(kDigits[static_cast<std::size_t>(nibble)]);
            }
        }
    }
    return out;
}

bool international_number(const sms_core::TpAddress& address) {
    return address.type_of_number() == 0b001 && address.digits.size() >= 5 &&
           address.digits.size() <= 15 &&
           std::all_of(address.digits.begin(), address.digits.end(), [](char c) {
               return c >= '0' && c <= '9';
           });
}

// A short code or a national number. (An alphanumeric one has no digits and is left out.)
json other_address(const sms_core::TpAddress& address) {
    return json{{"sMaddressType", "OTHER"}, {"sMaddressData", address.digits}};
}

} // namespace

std::optional<ChargingMode> parse_charging_mode(std::string_view value) {
    if (value == "ECUR") {
        return ChargingMode::Ecur;
    }
    if (value == "IEC") {
        return ChargingMode::Iec;
    }
    if (value == "PEC") {
        return ChargingMode::Pec;
    }
    return std::nullopt;
}

std::optional<std::uint8_t> data_coding_scheme_of(std::span<const std::uint8_t> tpdu, bool submit) {
    // TS 23.040 9.2.2.2 SMS-SUBMIT: first octet, TP-MR, TP-DA, TP-PID, TP-DCS;
    // 9.2.2.1 SMS-DELIVER: first octet, TP-OA, TP-PID, TP-DCS.
    const std::size_t address_at = submit ? 2 : 1;
    if (tpdu.size() <= address_at) {
        return std::nullopt;
    }
    std::size_t consumed = 0;
    if (!sms_core::decode_tp_address(tpdu.subspan(address_at), consumed)) {
        return std::nullopt;
    }
    const std::size_t dcs_at = address_at + consumed + 1;
    return dcs_at < tpdu.size() ? std::optional<std::uint8_t>(tpdu[dcs_at]) : std::nullopt;
}

json sms_charging_information(const ChargedSms& sms, std::optional<std::uint8_t> failure) {
    json info = json::object();
    json served = json::object();
    json other = json::object();
    if (sms.gpsi) {
        served[sms.mobile_originated ? "originatorGPSI" : "recipientGPSI"] = *sms.gpsi;
    }
    if (sms.other_party && !sms.other_party->digits.empty()) {
        if (international_number(*sms.other_party)) {
            other[sms.mobile_originated ? "recipientGPSI" : "originatorGPSI"] =
                "msisdn-" + sms.other_party->digits;
        } else if (sms.mobile_originated) {
            other["recipientOtherAddresses"] =
                json::array({{{"recipientAddressInfo", other_address(*sms.other_party)}}});
        } else {
            other["originatorOtherAddress"] = other_address(*sms.other_party);
        }
    }
    auto& originator = sms.mobile_originated ? served : other;
    auto& recipient = sms.mobile_originated ? other : served;
    if (sms.mobile_originated) {
        originator["sMOriginatorInterface"] = json{{"interfaceType", "MOBILE_ORIGINATING"}};
    } else {
        recipient["sMDestinationInterface"] = json{{"interfaceType", "MOBILE_TERMINATING"}};
    }
    if (!originator.empty()) {
        info["originatorInfo"] = originator;
    }
    if (!recipient.empty()) {
        info["recipientInfo"] = json::array({recipient});
    }
    if (sms.pei) {
        info["userEquipmentInfo"] = *sms.pei;
    }
    if (sms.user_location) {
        info["userLocationinfo"] = *sms.user_location;
    }
    if (sms.ue_time_zone) {
        info["uetimeZone"] = *sms.ue_time_zone;
    }
    if (sms.rat_type) {
        info["rATType"] = *sms.rat_type;
    }
    if (const auto sc = rp_address_digits(sms.service_centre); !sc.empty()) {
        info["sMSCAddress"] = sc;
    }
    if (sms.data_coding_scheme) {
        info["sMDataCodingScheme"] = *sms.data_coding_scheme;
    }
    info["sMMessageType"] = sms.mobile_originated ? "SUBMISSION" : "DELIVERY";
    if (sms.message_reference) {
        info["messageReference"] = std::to_string(*sms.message_reference);
    }
    if (failure) {
        info["sMSresult"] =
            *failure; // "the result of the attempted SM transaction, if unsuccessful"
    }
    return info;
}

SmsCharging::SmsCharging(ChargingPolicy policy,
                         std::string smsf_instance_id,
                         json plmn_id,
                         sbi_core::http2::TlsConfig tls)
    : policy_(std::move(policy)), smsf_instance_id_(std::move(smsf_instance_id)),
      plmn_id_(std::move(plmn_id)), client_(std::move(tls)) {
    client_.set_timeouts(policy_.timeout, policy_.timeout);
    for (std::size_t i = 0; i < std::max<std::size_t>(1, policy_.workers); ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

SmsCharging::~SmsCharging() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    for (auto& worker : workers_) {
        worker.join();
    }
}

json SmsCharging::request_body(const ChargedSms& sms,
                               std::uint32_t sequence,
                               std::optional<std::uint8_t> failure) const {
    // TS 32.274 table 6.2a.1.2.1.1. No Multiple Unit Usage: that is for more than one SMS.
    json body{{"subscriberIdentifier", sms.supi},
              {"nfConsumerIdentification",
               {{"nodeFunctionality", "SMSF"}, {"nFName", smsf_instance_id_}}},
              {"invocationTimeStamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
              {"invocationSequenceNumber", sequence},
              {"sMSChargingInformation", sms_charging_information(sms, failure)}};
    if (!plmn_id_.is_null()) {
        body["nfConsumerIdentification"]["nFPLMNID"] = plmn_id_;
    }
    if (policy_.mode != ChargingMode::Ecur) {
        body["oneTimeEvent"] = true;
        body["oneTimeEventType"] = policy_.mode == ChargingMode::Iec ? "IEC" : "PEC";
    }
    // Read back through the generated DTO, so a wrong shape fails here.
    return body.get<sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging>();
}

tl::expected<sbi_core::http2::ClientResponse, std::string> SmsCharging::post(
    const std::string& url, const std::string& body, const std::string& idempotency_key) {
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = url;
    req.headers.emplace("content-type", "application/json");
    // TS 29.500 5.2.8: a repeated request is recognised and not charged twice.
    req.headers.emplace(std::string(sbi_core::headers::kRequestInfo),
                        "idempotency-key=" + idempotency_key);
    req.body = body;
    return client_.send(req);
}

tl::expected<ChargingTicket, ChargingRefusal> SmsCharging::authorize(const ChargedSms& sms) {
    if (sms.mobile_originated ? !policy_.charge_mo : !policy_.charge_mt) {
        return ChargingTicket{};
    }
    if (policy_.mode == ChargingMode::Pec) {
        return ChargingTicket{.sms = sms, .resource = {}};
    }
    const auto unavailable =
        [&](const std::string& why) -> tl::expected<ChargingTicket, ChargingRefusal> {
        spdlog::warn("smsf: no charging verdict for the SMS of {} ({}): {}",
                     sms.supi,
                     why,
                     policy_.continue_on_chf_failure ? "carried uncharged" : "refused");
        if (policy_.continue_on_chf_failure) {
            return ChargingTicket{};
        }
        return tl::unexpected(ChargingRefusal::ChfFailure);
    };
    std::string body;
    try {
        body = request_body(sms, 1, std::nullopt).dump();
    } catch (const json::exception& e) {
        return unavailable(std::string("charging request: ") + e.what());
    }
    const auto resp =
        post(policy_.chf_base_url + kChargingData, body, sbi_core::generate_uuid_v4());
    if (!resp) {
        return unavailable(resp.error());
    }
    if (resp->status == 201) {
        if (policy_.mode == ChargingMode::Iec) {
            return ChargingTicket{};
        }
        const auto location = resp->headers.find("location");
        const auto slash =
            location == resp->headers.end() ? std::string::npos : location->second.rfind('/');
        if (slash == std::string::npos || slash + 1 == location->second.size()) {
            return unavailable("201 without a Location");
        }
        return ChargingTicket{.sms = sms,
                              .resource = policy_.chf_base_url + kChargingData +
                                          location->second.substr(slash)};
    }
    if (resp->status == 403) {
        const auto problem = json::parse(resp->body, nullptr, false);
        // TS 32.291 table 6.1.7.3-1: "the service can be allowed to the end user without any
        // charging".
        if (problem.is_object() && problem.contains("cause") &&
            problem.at("cause") == "CHARGING_NOT_APPLICABLE") {
            return ChargingTicket{};
        }
        spdlog::info("smsf: the CHF refused the SMS of {}: {}", sms.supi, resp->body);
        return tl::unexpected(ChargingRefusal::NotCovered);
    }
    return unavailable("the CHF answered " + std::to_string(resp->status));
}

void SmsCharging::report(ChargingTicket ticket, std::optional<std::uint8_t> failure) {
    if (!ticket.sms) {
        return;
    }
    Report report;
    try {
        report.body = request_body(*ticket.sms, ticket.resource.empty() ? 1 : 2, failure).dump();
    } catch (const json::exception& e) {
        spdlog::error("smsf: SMS outcome of {} not charged: {}", ticket.sms->supi, e.what());
        return;
    }
    report.url = ticket.resource.empty() ? policy_.chf_base_url + kChargingData
                                         : ticket.resource + "/release";
    report.idempotency_key = sbi_core::generate_uuid_v4();
    report.supi = ticket.sms->supi;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (queue_.size() >= policy_.max_queued) {
            spdlog::error("smsf: SMS outcome of {} not charged: {} reports already wait for the "
                          "CHF ({})",
                          report.supi,
                          queue_.size(),
                          report.url);
            return;
        }
        queue_.push_back(std::move(report));
    }
    cv_.notify_one();
}

void SmsCharging::send_report(const Report& report) {
    for (std::size_t attempt = 1;; ++attempt) {
        const auto resp = post(report.url, report.body, report.idempotency_key);
        if (resp && (resp->status == 201 || resp->status == 204)) {
            return;
        }
        const auto why = resp ? std::to_string(resp->status) + " " + resp->body : resp.error();
        // A 4xx will not change by asking again.
        const bool final = resp && resp->status >= 400 && resp->status < 500 && resp->status != 429;
        std::unique_lock<std::mutex> lock(mutex_);
        if (final || attempt >= policy_.report_attempts || stopping_) {
            spdlog::error("smsf: the CHF did not take the SMS outcome of {} after {} attempt(s), "
                          "{}: {}",
                          report.supi,
                          attempt,
                          report.url,
                          why);
            return;
        }
        spdlog::warn("smsf: SMS outcome of {} not taken ({}), trying again", report.supi, why);
        cv_.wait_for(lock, policy_.retry_interval, [this] { return stopping_; });
    }
}

void SmsCharging::run() {
    for (;;) {
        Report report;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) {
                return;
            }
            report = std::move(queue_.front());
            queue_.pop_front();
        }
        send_report(report);
    }
}

} // namespace smsf
