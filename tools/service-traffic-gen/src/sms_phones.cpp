#include "sms_phones.hpp"

#include "sbi_core/multipart.hpp"

#include <spdlog/spdlog.h>

#include <stdexcept>

namespace service_traffic {
namespace {

using namespace std::chrono_literals;
using nlohmann::json;
using sms_core::Bytes;
namespace http2 = sbi_core::http2;

constexpr std::uint8_t kReference = 0x21;

http2::ClientRequest
request(const char* method, std::string url, const std::string& type, std::string body) {
    http2::ClientRequest r;
    r.method = method;
    r.url = std::move(url);
    r.headers.emplace("content-type", type);
    r.body = std::move(body);
    return r;
}

// CP-DATA(RP-DATA [SMS-SUBMIT "hellohello" to `to`]) as a phone sends it.
Bytes submit(const std::string& to, const std::string& service_centre) {
    Bytes tpdu = {0x01, 0x07}; // SMS-SUBMIT without TP-VP; TP-MR
    const auto da = sms_core::encode_tp_address(to, 0x91);
    tpdu.insert(tpdu.end(), da.begin(), da.end());
    const Bytes rest = {0x00, // TP-PID
                        0x00, // TP-DCS: GSM 7 bit
                        10,   // TP-UDL in septets
                        0xE8,
                        0x32,
                        0x9B,
                        0xFD,
                        0x46,
                        0x97,
                        0xD9,
                        0xEC,
                        0x37};
    tpdu.insert(tpdu.end(), rest.begin(), rest.end());
    sms_core::RpMessage rp;
    rp.mti = sms_core::RpMti::DataMsToNetwork;
    rp.message_reference = kReference;
    // A TP address is Address-Length + Type-of-Address + digits; an RP address has the last two.
    const auto sc = sms_core::encode_tp_address(service_centre, 0x91);
    rp.destination_address.assign(sc.begin() + 1, sc.end());
    rp.user_data = std::move(tpdu);
    sms_core::CpMessage cp;
    cp.ti_value = 1;
    cp.rpdu = sms_core::encode_rp(rp);
    return sms_core::encode_cp(cp);
}

} // namespace

SmsConfig sms_config_of(const json& s) {
    SmsConfig c;
    c.nrf_base = s.at("nrf_base_url").get<std::string>();
    c.smsf_base = s.at("smsf_base_url").get<std::string>();
    c.listen_address = s.at("listen_address").get<std::string>();
    c.listen_port = s.at("listen_port").get<std::uint16_t>();
    c.nf_instance_id = s.at("nf_instance_id").get<std::string>();
    c.amf_id = s.at("amf_id").get<std::string>();
    c.tls.cert_path = s.at("cert").get<std::string>();
    c.tls.key_path = s.at("key").get<std::string>();
    c.tls.ca_path = s.at("ca").get<std::string>();
    c.first_imsi = std::stoull(s.at("first_imsi").get<std::string>());
    c.first_msisdn = std::stoull(s.at("first_msisdn").get<std::string>());
    c.service_centre = s.at("service_centre").get<std::string>();
    c.answer_within = std::chrono::milliseconds(s.at("answer_timeout_ms").get<int>());
    c.phone_workers = s.at("phone_workers").get<std::uint32_t>();
    c.heartbeat = std::chrono::seconds(s.value("heartbeat_seconds", 15));
    if (c.phone_workers == 0 || c.heartbeat <= 0s || c.answer_within <= 0ms ||
        c.service_centre.empty()) {
        throw std::invalid_argument(
            "service traffic: sms needs phone_workers, answer_timeout_ms and service_centre");
    }
    return c;
}

SmsPhones::SmsPhones(SmsConfig config)
    : config_(std::move(config)), nrf_client_(config_.tls),
      tokens_(nrf_client_, config_.nrf_base + "/oauth2/token", config_.nf_instance_id, 1s),
      client_(config_.tls),
      server_(ioc_, config_.listen_address, config_.listen_port, config_.tls) {
    sbi_core::attach_tokens(client_, tokens_);
    sbi_core::nrf::Registration self{.nrf_base = config_.nrf_base,
                                     .nf_instance_id = config_.nf_instance_id,
                                     .profile = {{"nfInstanceId", config_.nf_instance_id},
                                                 {"nfType", "AF"},
                                                 {"nfStatus", "REGISTERED"},
                                                 {"ipv4Addresses", json::array({"127.0.0.1"})},
                                                 {"heartBeatTimer", 2 * config_.heartbeat.count()}},
                                     .log_name = "service-traffic",
                                     .on_registered = [this] { tokens_.clear_backoff(); }};
    if (!sbi_core::nrf::register_instance(nrf_client_, self)) {
        spdlog::warn("not registered at the NRF yet; the heart-beat registers again");
    }
    server_.add_route("POST",
                      "/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages",
                      [this](const http2::Request& r) { return downlink(r); });
    server_.add_route(
        "PUT", "/namf-mt/v1/ue-contexts/{ueContextId}/ue-reachind", [](const http2::Request&) {
            return http2::Response::json(200, R"({"reachability":"REACHABLE"})");
        });
    server_.start();
    for (int i = 0; i < 2; ++i) {
        server_threads_.emplace_back([this] { ioc_.run(); });
    }
    for (std::uint32_t i = 0; i < config_.phone_workers; ++i) {
        phones_.emplace_back([this](const std::stop_token& stop) { answer_arrivals(stop); });
    }
    heartbeats_ = std::jthread([this, self](const std::stop_token& stop) {
        // With a token: the NRF refuses a heart-beat without one. nrf_client_ fetches the tokens
        // and so cannot send them itself.
        http2::Client client(config_.tls);
        sbi_core::attach_tokens(client, tokens_);
        sbi_core::nrf::run_heartbeats(client, self, config_.heartbeat, stop);
    });
}

SmsPhones::~SmsPhones() {
    heartbeats_.request_stop();
    for (auto& p : phones_) {
        p.request_stop();
    }
    heartbeats_.join();
    phones_.clear();
    guard_.reset();
    ioc_.stop();
    for (auto& t : server_threads_) {
        t.join();
    }
}

std::string SmsPhones::msisdn_of(const std::string& imsi) const {
    return std::to_string(config_.first_msisdn + (std::stoull(imsi) - config_.first_imsi));
}

bool SmsPhones::activate(const std::string& imsi) {
    const auto supi = "imsi-" + imsi;
    {
        const std::lock_guard lock(mutex_);
        if (active_.contains(supi)) {
            return true;
        }
    }
    const auto r = client_.send(request("PUT",
                                        config_.smsf_base + "/nsmsf-sms/v2/ue-contexts/" + supi,
                                        "application/json",
                                        json{{"supi", supi},
                                             {"gpsi", "msisdn-" + msisdn_of(imsi)},
                                             {"amfId", config_.amf_id},
                                             {"accessType", "3GPP_ACCESS"}}
                                            .dump()));
    if (!r || (r->status != 201 && r->status != 204)) {
        spdlog::warn("SMS not activated for a phone: {}",
                     r ? std::to_string(r->status) + " " + r->body : r.error());
        return false;
    }
    const std::lock_guard lock(mutex_);
    active_.insert(supi);
    return true;
}

bool SmsPhones::wait_ready(const std::string& imsi, std::chrono::milliseconds limit) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!activate(imsi)) {
        if (std::chrono::steady_clock::now() >= until) {
            return false;
        }
        std::this_thread::sleep_for(1s);
    }
    return true;
}

bool SmsPhones::uplink(const std::string& supi, const Bytes& payload) {
    sbi_core::multipart::Part first;
    first.content_type = "application/json";
    first.body =
        json{{"smsRecordId", "service-traffic"}, {"smsPayload", {{"contentId", "sms"}}}}.dump();
    sbi_core::multipart::Part second;
    second.content_type = "application/vnd.3gpp.sms";
    second.content_id = "sms";
    second.body.assign(payload.begin(), payload.end());
    const auto encoded = sbi_core::multipart::encode({first, second});
    const auto r =
        client_.send(request("POST",
                             config_.smsf_base + "/nsmsf-sms/v2/ue-contexts/" + supi + "/sendsms",
                             encoded.content_type_header,
                             encoded.body));
    if (!r || r->status != 200) {
        spdlog::warn("UplinkSMS refused: {}",
                     r ? std::to_string(r->status) + " " + r->body : r.error());
        return false;
    }
    return true;
}

SmsPhones::Result SmsPhones::send(const std::string& from, const std::string& to) {
    if (!activate(from) || !activate(to)) {
        return Result::Failed;
    }
    const auto supi = "imsi-" + from;
    {
        std::unique_lock lock(mutex_);
        // TS 24.011 3.2: one SMS at a time in one direction.
        if (!changed_.wait_for(
                lock, config_.answer_within, [&] { return !sending_.contains(supi); })) {
            return Result::Failed;
        }
        sending_.emplace(supi, Submission{});
    }
    std::optional<sms_core::RpMessage> reply;
    if (uplink(supi, submit(msisdn_of(to), config_.service_centre))) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(
            lock, config_.answer_within, [&] { return sending_.at(supi).reply.has_value(); });
        reply = sending_.at(supi).reply;
    }
    {
        const std::lock_guard lock(mutex_);
        sending_.erase(supi);
    }
    changed_.notify_all();
    if (!reply) {
        return Result::Failed;
    }
    return reply->mti == sms_core::RpMti::AckNetworkToMs ? Result::Accepted : Result::Refused;
}

http2::Response SmsPhones::downlink(const http2::Request& request) {
    const auto supi = request.path_params.at("ueContextId");
    const auto type = request.headers.find("content-type");
    if (type == request.headers.end()) {
        return http2::Response::json(400, R"({"title":"Bad Request","status":400})");
    }
    const auto parts = sbi_core::multipart::parse(type->second, request.body);
    if (parts) {
        for (const auto& part : *parts) {
            if (part.content_id != "n1Message") {
                continue;
            }
            const Bytes bytes(part.body.begin(), part.body.end());
            const auto cp = sms_core::decode_cp(bytes);
            const auto rp = cp && cp->type == sms_core::CpMessageType::Data
                                ? sms_core::decode_rp(cp->rpdu)
                                : tl::expected<sms_core::RpMessage, std::string>(tl::unexpect, "");
            if (!rp) {
                continue; // CP-ACK
            }
            const std::lock_guard lock(mutex_);
            if (rp->mti == sms_core::RpMti::DataNetworkToMs) {
                arrived_.push_back({supi, *cp, *rp});
            } else if (const auto it = sending_.find(supi); it != sending_.end()) {
                it->second.reply = *rp;
            }
        }
        changed_.notify_all();
    }
    return http2::Response::json(200, R"({"cause":"N1_N2_TRANSFER_INITIATED"})");
}

void SmsPhones::answer_arrivals(const std::stop_token& stop) {
    while (true) {
        Arrived sms;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [&] { return !arrived_.empty(); })) {
                return;
            }
            sms = std::move(arrived_.front());
            arrived_.pop_front();
        }
        sms_core::RpMessage ack;
        ack.mti = sms_core::RpMti::AckMsToNetwork;
        ack.message_reference = sms.rp.message_reference;
        ack.user_data = Bytes{0x00, 0x00}; // SMS-DELIVER-REPORT without parameters
        if (uplink(sms.supi, sms_core::encode_cp(sms_core::make_cp_ack(sms.cp))) &&
            uplink(sms.supi,
                   sms_core::encode_cp(
                       sms_core::make_cp_data_reply(sms.cp, sms_core::encode_rp(ack))))) {
            ++delivered_;
        }
    }
}

} // namespace service_traffic
