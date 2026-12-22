#include "gmsc.hpp"

#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

// TS29503_Nudm_UECM.yaml RoutingInfoSm*, TS29503_Nudm_EE.yaml EeSubscription (grouped header).
#include "TS26510_CommonData_grp.hpp"
#include "TS29577_Nipsmgw_SMService.hpp" // SmsData / SmsDeliveryData, as TS29540 send-mt-sms uses
#include "sms_core/sms.hpp"

namespace smsc {

using nlohmann::json;

namespace {

constexpr const char* kPayloadId = "smsPayload";
constexpr std::uint8_t kRpCauseMemoryCapacityExceeded = 22; // TS 24.011 table 8.4 part 2

std::string cause_of(const std::string& body) {
    try {
        return json::parse(body).value("cause", std::string{});
    } catch (const json::exception&) {
        return {};
    }
}

Outcome outcome(Verdict v, std::string why) {
    return Outcome{v, std::move(why)};
}

} // namespace

Outcome classify_routing_error(long status, const std::string& cause) {
    const auto why = "SendRoutingInfoForSM " + std::to_string(status) + " " + cause;
    if (status == 404 && cause == "USER_NOT_FOUND") {
        return outcome(Verdict::UnknownUser, why);
    }
    // 404 without USER_NOT_FOUND: the user exists but no SMSF is registered (TS 23.540 5.1.5
    // step 4, "absent subscriber for SM").
    if (status == 404) {
        return outcome(Verdict::Absent, why);
    }
    return outcome(Verdict::TryAgainLater, why);
}

Outcome classify_mt_error(long status, const std::string& cause) {
    const auto why = "MtForwardSm " + std::to_string(status) + " " + cause;
    // TS 23.540 5.1.5 step 7: "e.g. UE is not reachable" -- the SMSF has no UE SMS context (404)
    // or got no answer from the UE / AMF (504, ADR-0486).
    if (status == 404 || status == 504) {
        return outcome(Verdict::Absent, why);
    }
    // ADR-0845: the recipient's subscription does not allow MT SMS; trying again cannot help.
    if (status == 403 && cause == "SERVICE_NOT_ALLOWED") {
        return outcome(Verdict::Rejected, why);
    }
    return outcome(Verdict::TryAgainLater, why);
}

Outcome classify_mt_report(std::span<const std::uint8_t> report, std::uint8_t message_reference) {
    const auto cp = sms_core::decode_cp(report);
    if (!cp || cp->type != sms_core::CpMessageType::Data) {
        return outcome(Verdict::TryAgainLater, "delivery report is not CP-DATA");
    }
    const auto rp = sms_core::decode_rp(cp->rpdu);
    if (!rp) {
        return outcome(Verdict::TryAgainLater, "delivery report RP layer: " + rp.error());
    }
    if (rp->message_reference != message_reference) {
        return outcome(Verdict::TryAgainLater, "delivery report for another RP-MR");
    }
    if (rp->mti == sms_core::RpMti::AckMsToNetwork) {
        return outcome(Verdict::Delivered, "RP-ACK");
    }
    if (rp->mti == sms_core::RpMti::ErrorMsToNetwork) {
        const int cause = rp->cause.value_or(0);
        if (cause == kRpCauseMemoryCapacityExceeded) {
            return outcome(Verdict::MemoryFull, "RP-ERROR #22 memory capacity exceeded");
        }
        return outcome(Verdict::Rejected, "RP-ERROR #" + std::to_string(cause));
    }
    return outcome(Verdict::TryAgainLater, "delivery report is neither RP-ACK nor RP-ERROR");
}

std::uint8_t mt_message_reference(const ClaimedMessage& m) {
    return static_cast<std::uint8_t>(m.id & 0xFF);
}

Bytes mt_payload(const ClaimedMessage& m, const std::string& sc_address_digits) {
    auto tpdu = m.deliver_tpdu;
    if (!tpdu.empty()) {
        // TS 23.040 9.2.3.2: TP-MMS (bit 2) is 0 when more messages are waiting.
        tpdu[0] = m.more_waiting ? static_cast<std::uint8_t>(tpdu[0] & ~0x04)
                                 : static_cast<std::uint8_t>(tpdu[0] | 0x04);
    }
    sms_core::RpMessage rp;
    rp.mti = sms_core::RpMti::DataNetworkToMs;
    rp.message_reference = mt_message_reference(m);
    // TS 24.011 8.2.5.1: RP-OA in the network -> MS direction is the SC address. encode_tp_address
    // gives length + TON/NPI + BCD; the RP element contents are TON/NPI + BCD.
    const auto address = sms_core::encode_tp_address(sc_address_digits, 0x91);
    rp.originator_address.assign(address.begin() + 1, address.end());
    rp.user_data = std::move(tpdu);
    sms_core::CpMessage cp;
    cp.ti_flag = false; // the SMS-GMSC's own transaction; the SMSF re-uses its own TI to the UE
    cp.ti_value = 0;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

Gmsc::Gmsc(SmsStore& store, GmscConfig config, sbi_core::http2::TlsConfig tls)
    : store_(store), config_(std::move(config)), client_(std::move(tls)) {
    const std::size_t n = config_.workers == 0 ? 1 : config_.workers;
    for (std::size_t i = 0; i < n; ++i) {
        workers_.emplace_back([this](const std::stop_token& stop) { run(stop); });
    }
}

Gmsc::~Gmsc() {
    for (auto& w : workers_) {
        w.request_stop();
    }
    cv_.notify_all();
    workers_.clear(); // joins
}

void Gmsc::nudge() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        nudged_ = true;
    }
    cv_.notify_all();
}

std::size_t Gmsc::on_alert(const std::string& recipient_gpsi, const std::string& event_type) {
    store_.clear_alert(recipient_gpsi, event_type);
    const auto due = store_.wake(recipient_gpsi);
    spdlog::info("smsc: {} for {}: {} message(s) due", event_type, recipient_gpsi, due);
    if (due > 0) {
        nudge();
    }
    return due;
}

void Gmsc::run(const std::stop_token& stop) {
    auto last_purge = std::chrono::steady_clock::now();
    while (!stop.stop_requested()) {
        std::optional<ClaimedMessage> claimed;
        try {
            claimed = store_.claim(config_.lease);
            if (std::chrono::steady_clock::now() - last_purge > std::chrono::minutes(10)) {
                last_purge = std::chrono::steady_clock::now();
                if (const auto n = store_.purge(config_.retention); n > 0) {
                    spdlog::info("smsc: purged {} finished message(s)", n);
                }
            }
        } catch (const std::exception& e) {
            spdlog::warn("smsc: queue unavailable: {}", e.what());
        }
        if (!claimed) {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, stop, config_.poll_interval, [this] { return nudged_; });
            nudged_ = false;
            continue;
        }
        const auto o = deliver(*claimed);
        try {
            settle(*claimed, o);
        } catch (const std::exception& e) {
            // The lease runs out and the message is claimed again: delivered at least once.
            spdlog::warn(
                "smsc: could not record the outcome of message {}: {}", claimed->id, e.what());
        }
    }
}

Outcome Gmsc::deliver(const ClaimedMessage& m) {
    // Step 3: Nudm_UECM_SendRoutingInfoForSM (GPSI).
    sbi_core::http2::ClientRequest sri;
    sri.method = "POST";
    sri.url = config_.udm_base_url + "/nudm-uecm/v1/" + m.recipient_gpsi +
              "/registrations/send-routing-info-sm";
    sri.headers.emplace("content-type", "application/json");
    sri.body = json(sbi_gen::RoutingInfoSmRequest{}).dump();
    const auto sri_resp = client_.send(sri);
    if (!sri_resp) {
        return outcome(Verdict::TryAgainLater, "SendRoutingInfoForSM: " + sri_resp.error());
    }
    if (sri_resp->status != 200) {
        return classify_routing_error(sri_resp->status, cause_of(sri_resp->body));
    }
    sbi_gen::RoutingInfoSmResponse routing;
    try {
        routing = json::parse(sri_resp->body).get<sbi_gen::RoutingInfoSmResponse>();
    } catch (const json::exception& e) {
        return outcome(Verdict::TryAgainLater,
                       std::string("SendRoutingInfoForSM 200: ") + e.what());
    }
    if (!routing.supi || (!routing.smsf3Gpp && !routing.smsfNon3Gpp)) {
        return outcome(Verdict::Absent, "SendRoutingInfoForSM: no SMSF registered");
    }

    // Step 5: Nsmsf_SMService_MtForwardSm. 3GPP access first when both are registered (5.1.2
    // step 5 leaves the order to operator policy; disclosed: one SMSF address, smsf_base_url).
    sbi_gen::SmsData_Nipsmgw_SMService data;
    data.smsPayload.contentId = kPayloadId;
    sbi_core::multipart::Part json_part;
    json_part.content_type = "application/json";
    json_part.body = json(data).dump();
    sbi_core::multipart::Part bin_part;
    bin_part.content_type = "application/vnd.3gpp.sms";
    bin_part.content_id = kPayloadId;
    const auto payload = mt_payload(m, config_.sc_address);
    bin_part.body.assign(payload.begin(), payload.end());
    const auto encoded = sbi_core::multipart::encode({json_part, bin_part});
    sbi_core::http2::ClientRequest mt;
    mt.method = "POST";
    mt.url = config_.smsf_base_url + "/nsmsf-sms/v2/ue-contexts/" + *routing.supi + "/send-mt-sms";
    mt.headers.emplace("content-type", encoded.content_type_header);
    mt.body = encoded.body;
    const auto mt_resp = client_.send(mt);
    if (!mt_resp) {
        return outcome(Verdict::TryAgainLater, "MtForwardSm: " + mt_resp.error());
    }
    if (mt_resp->status != 200) {
        return classify_mt_error(mt_resp->status, cause_of(mt_resp->body));
    }
    const auto ct = mt_resp->headers.find("content-type");
    if (ct == mt_resp->headers.end()) {
        return outcome(Verdict::TryAgainLater, "MtForwardSm 200 without a content-type");
    }
    const auto parts = sbi_core::multipart::parse(ct->second, mt_resp->body);
    if (!parts || parts->empty()) {
        return outcome(Verdict::TryAgainLater, "MtForwardSm 200 is not multipart/related");
    }
    std::string content_id;
    try {
        content_id = json::parse((*parts)[0].body)
                         .get<sbi_gen::SmsDeliveryData_Nipsmgw_SMService>()
                         .smsPayload.contentId;
    } catch (const json::exception& e) {
        return outcome(Verdict::TryAgainLater, std::string("MtForwardSm 200: ") + e.what());
    }
    for (const auto& part : *parts) {
        if (part.content_id && *part.content_id == content_id) {
            const Bytes report(part.body.begin(), part.body.end());
            return classify_mt_report(report, mt_message_reference(m));
        }
    }
    return outcome(Verdict::TryAgainLater, "MtForwardSm 200 without the report part");
}

void Gmsc::settle(const ClaimedMessage& m, const Outcome& o) {
    switch (o.verdict) {
        case Verdict::Delivered:
            store_.delivered(m.id);
            spdlog::info("smsc: message {} delivered to {}", m.id, m.recipient_gpsi);
            if (m.more_waiting) {
                nudge();
            }
            return;
        case Verdict::UnknownUser:
        case Verdict::Rejected:
            store_.failed(m.id, o.why);
            spdlog::info("smsc: message {} to {} failed: {}", m.id, m.recipient_gpsi, o.why);
            if (m.more_waiting) {
                nudge();
            }
            return;
        case Verdict::Absent:
            subscribe_alert(m.recipient_gpsi, kEventReachability);
            store_.retry_later(m.id, config_.retry, o.why);
            return;
        case Verdict::MemoryFull:
            subscribe_alert(m.recipient_gpsi, kEventMemory);
            store_.retry_later(m.id, config_.retry, o.why);
            return;
        case Verdict::TryAgainLater:
            spdlog::warn("smsc: message {} to {}: {}", m.id, m.recipient_gpsi, o.why);
            store_.retry_later(m.id, config_.transient_retry, o.why);
            return;
    }
}

void Gmsc::subscribe_alert(const std::string& recipient_gpsi, const char* event_type) {
    if (store_.alert_pending(recipient_gpsi, event_type)) {
        return;
    }
    // TS 23.540 5.1.5 step 11: Nudm_EventExposure_Subscribe, one-shot (the UDM deletes it when it
    // notifies, 5.1.8 step 3-4).
    sbi_gen::MonitoringConfiguration_Nudm_EE cfg;
    cfg.eventType.value = event_type;
    sbi_gen::EeSubscription_Nudm_EE sub;
    std::string path = kAlertPath;
    path.replace(path.find("{gpsi}"), 6, recipient_gpsi);
    sub.callbackReference = config_.callback_base_url + path;
    sub.monitoringConfigurations = json{{"1", json(cfg)}};
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = config_.udm_base_url + "/nudm-ee/v1/" + recipient_gpsi + "/ee-subscriptions";
    req.headers.emplace("content-type", "application/json");
    req.body = json(sub).dump();
    const auto resp = client_.send(req);
    if (!resp || resp->status != 201) {
        spdlog::warn("smsc: Nudm_EE subscribe {} for {} failed ({}); the retry timer stays",
                     event_type,
                     recipient_gpsi,
                     resp ? std::to_string(resp->status) : resp.error());
        return;
    }
    const auto location = resp->headers.find("location");
    store_.record_alert(
        recipient_gpsi, event_type, location == resp->headers.end() ? "" : location->second);
    spdlog::info("smsc: subscribed {} for {}", event_type, recipient_gpsi);
}

} // namespace smsc
