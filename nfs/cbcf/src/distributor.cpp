#include "distributor.hpp"

#include "sbi_core/multipart.hpp"
#include "sbi_core/nf_service.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <future>

namespace cbcf {

using nlohmann::json;
namespace warning = ngap::warning;

namespace {

constexpr std::size_t kMostRestarted = 100000;

json plmn_json(const warning::Plmn& plmn) {
    return {{"mcc", plmn.mcc}, {"mnc", plmn.mnc}};
}
// TS 29.571 GlobalRanNodeId: gNBValue has as many hexadecimal digits as the bits need.
json node_json(const warning::GnbId& gnb) {
    return {{"plmnId", plmn_json(gnb.plmn)},
            {"gNbId",
             {{"bitLength", gnb.bits},
              {"gNBValue", fmt::format("{:0{}x}", gnb.value, (gnb.bits + 3) / 4)}}}};
}

std::optional<json> body_of(const tl::expected<sbi_core::http2::ClientResponse, std::string>& r) {
    if (!r.has_value()) {
        return std::nullopt;
    }
    auto body = json::parse(r->body, nullptr, false);
    return body.is_object() ? std::make_optional<json>(std::move(body)) : std::nullopt;
}

} // namespace

Distributor::Distributor(Settings settings, Warnings& warnings, sbi_core::http2::TlsConfig tls)
    : settings_(std::move(settings)), warnings_(warnings), client_(std::move(tls)) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

void Distributor::wake() {
    {
        const std::lock_guard lock(mutex_);
        awake_ = true;
    }
    changed_.notify_all();
}

bool Distributor::knows(const std::string& amf) {
    const std::lock_guard lock(mutex_);
    return amfs_.contains(amf);
}

json Distributor::amfs() {
    const std::lock_guard lock(mutex_);
    auto out = json::array();
    for (const auto& [id, amf] : amfs_) {
        out.push_back(json{{"nfInstanceIds", amf.instances},
                           {"apiRoot", amf.root},
                           {"reached", amf.reached},
                           {"subscribed", amf.subscribed}});
    }
    return out;
}

void Distributor::run(const std::stop_token& stop) {
    auto next_refresh = std::chrono::steady_clock::now();
    while (!stop.stop_requested()) {
        bool all_done = true;
        try {
            const bool refresh = std::chrono::steady_clock::now() >= next_refresh;
            if (refresh) {
                all_done = discover();
                if (all_done) {
                    next_refresh = std::chrono::steady_clock::now() + settings_.refresh;
                }
            }
            std::map<std::string, Amf> amfs;
            {
                const std::lock_guard lock(mutex_);
                awake_ = false;
                amfs = amfs_;
            }
            // At once, so that one without an answer does not hold up the others.
            std::vector<std::future<void>> work;
            for (auto& [id, amf] : amfs) {
                work.push_back(std::async(std::launch::async, [this, refresh, &id, &amf] {
                    // The subscription first, or the answers of the gNBs are lost. A warning goes
                    // out without one, too.
                    const bool renew = refresh && amf.subscribed;
                    if (!amf.subscribed) {
                        amf.subscribed = subscribe(id, amf);
                    }
                    amf.reached = bring(id, amf);
                    if (renew) { // an AMF may lose its subscriptions with a restart
                        amf.subscribed = subscribe(id, amf);
                    }
                }));
            }
            for (auto& w : work) {
                w.get();
            }
            for (const auto& [id, amf] : amfs) {
                all_done = all_done && amf.reached && amf.subscribed;
            }
            const std::lock_guard lock(mutex_);
            amfs_ = std::move(amfs);
        } catch (const std::exception& e) {
            spdlog::error("cbcf: {}", e.what());
            all_done = false;
        }

        auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(
            next_refresh - std::chrono::steady_clock::now());
        if (const auto end = warnings_.next_end(); end.has_value()) {
            wait = std::min(
                wait, std::chrono::duration_cast<std::chrono::milliseconds>(*end - Clock::now()));
        }
        if (!all_done) {
            wait = std::min(wait, settings_.retry);
        }
        wait = std::max(wait, std::chrono::milliseconds(all_done ? 10 : 500));
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, stop, wait, [this] { return awake_; });
    }
}

// All AMFs of the network: TS 23.041 9A.2.1 step 3.
bool Distributor::discover() {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = settings_.nrf_base +
              "/nnrf-disc/v1/nf-instances?target-nf-type=AMF&requester-nf-type=CBCF"
              "&service-names=namf-comm";
    const auto resp = client_.send(req);
    const auto body = body_of(resp);
    if (!body.has_value() || resp->status != 200) {
        spdlog::warn("cbcf: the NRF gives no list of AMFs, the known ones stay: {}",
                     resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
        return false;
    }
    std::map<std::string, std::set<std::string>> found; // the instances at an address
    for (const auto& profile : body->at("nfInstances")) {
        for (const char* list : {"nfServiceList", "nfServices"}) {
            for (const auto& service : profile.value(list, json::array())) {
                const auto root = service.value("serviceName", "") == "namf-comm"
                                      ? sbi_core::nrf::service_api_root(profile, service)
                                      : std::nullopt;
                if (root.has_value()) {
                    found[*root].insert(profile.at("nfInstanceId").get<std::string>());
                }
            }
        }
    }
    const std::lock_guard lock(mutex_);
    std::erase_if(amfs_, [&](auto& a) {
        // A new instance at an address is a new AMF. The NRF may still have the one of before.
        const auto it = found.find(a.second.root);
        if (it == found.end() || !std::ranges::includes(a.second.instances, it->second)) {
            return true;
        }
        a.second.instances = std::move(it->second);
        found.erase(it);
        return false;
    });
    for (auto& [root, instances] : found) {
        spdlog::info("cbcf: a new AMF at {}", root);
        auto& amf = amfs_[sbi_core::generate_uuid_v4()];
        amf.root = root;
        amf.instances = std::move(instances);
    }
    std::erase_if(restarted_, [&](const Restarted& r) { return !amfs_.contains(r.amf); });
    return true;
}

bool Distributor::subscribe(const std::string& id, Amf& amf) {
    std::vector<std::string> made;
    for (const auto& [information_class, path] :
         {std::pair{"PWS-BCAL", "/areas"}, std::pair{"PWS-RF", "/restarts"}}) {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = amf.root + "/namf-comm/v1/non-ue-n2-messages/subscriptions";
        req.headers.emplace("content-type", "application/json");
        req.body = json{{"n2InformationClass", information_class},
                        {"n2NotifyCallbackUri", settings_.callback_base + "/" + id + path},
                        {"nfId", settings_.nf_instance_id}}
                       .dump();
        const auto resp = client_.send(req);
        if (!resp.has_value() || resp->status != 201) {
            spdlog::warn("cbcf: no subscription {} at AMF {}: {}",
                         information_class,
                         id,
                         resp.has_value() ? "HTTP " + std::to_string(resp->status) : resp.error());
            break;
        }
        if (const auto location = resp->headers.find("location"); location != resp->headers.end()) {
            made.push_back(location->second.starts_with("/") ? amf.root + location->second
                                                             : location->second);
        }
    }
    if (made.size() < 2) {
        return false;
    }
    for (const auto& old : amf.subscriptions) {
        sbi_core::http2::ClientRequest req;
        req.method = "DELETE";
        req.url = old;
        (void)client_.send(req); // 404 when the AMF has replaced or lost it
    }
    amf.subscriptions = made;
    return true;
}

bool Distributor::bring(const std::string& id, Amf& amf) {
    for (const auto& order : warnings_.orders(id, Clock::now())) {
        if (!send(amf, order, nullptr)) {
            return false;
        }
        warnings_.delivered(id, order);
    }
    std::deque<Restarted> restarted;
    {
        const std::lock_guard lock(mutex_);
        const auto mine = std::ranges::stable_partition(
            restarted_, [&](const Restarted& r) { return r.amf != id; });
        restarted.assign(mine.begin(), mine.end());
        restarted_.erase(mine.begin(), mine.end());
    }
    while (!restarted.empty()) {
        for (const auto& order : warnings_.on_air(Clock::now())) {
            if (!send(amf, order, restarted.front().node)) {
                const std::lock_guard lock(mutex_);
                restarted_.insert(restarted_.end(), restarted.begin(), restarted.end());
                return false;
            }
        }
        restarted.pop_front();
    }
    return true;
}

bool Distributor::send(const Amf& amf, const Order& order, const json& node) {
    const auto& message = order.message;
    const auto pdu = order.cancel
                         ? warning::encode_cancel(message.message_id, message.serial, message.area)
                         : warning::encode(message);
    if (pdu.empty()) {
        spdlog::error(
            "cbcf: warning {:04x}/{:04x} cannot be coded", message.message_id, message.serial);
        return true;
    }
    json data{
        {"n2Information",
         {{"n2InformationClass", "PWS"},
          {"pwsInfo",
           {{"messageIdentifier", message.message_id},
            {"serialNumber", message.serial},
            {"pwsContainer",
             {{"ngapMessageType", order.cancel ? warning::kPwsCancel : warning::kWriteReplace},
              {"ngapData", {{"contentId", "n2"}}}}},
            {"sendRanResponse", true},
            {"nfId", settings_.nf_instance_id}}}}}};
    if (!node.is_null()) {
        data["globalRanNodeList"] = json::array({node});
    } else {
        data["ratSelector"] = "NR";
        if (const auto* tais = std::get_if<std::vector<warning::Tai>>(&message.area)) {
            for (const auto& tai : *tais) {
                data["taiList"].push_back(
                    json{{"plmnId", plmn_json(tai.plmn)}, {"tac", fmt::format("{:06x}", tai.tac)}});
            }
        }
    }
    const auto body = sbi_core::multipart::encode(
        {{"application/json", std::nullopt, data.dump()},
         {"application/vnd.3gpp.ngap", "n2", std::string(pdu.begin(), pdu.end())}});
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = amf.root + "/namf-comm/v1/non-ue-n2-messages/transfer";
    req.headers.emplace("content-type", body.content_type_header);
    req.body = body.body;
    const auto resp = client_.send(req);
    const auto log = [&](const auto level, const std::string& what) {
        spdlog::log(level,
                    "cbcf: {} {:04x}/{:04x} to {}: {}",
                    order.cancel ? "cancel" : "warning",
                    message.message_id,
                    message.serial,
                    amf.root,
                    what);
    };
    if (!resp.has_value()) {
        log(spdlog::level::warn, resp.error());
        return false;
    }
    if (resp->status == 200) {
        log(spdlog::level::info, "sent");
        return true;
    }
    if (resp->status == 404) { // none of its gNBs serves the area
        log(spdlog::level::info, "not in its area");
        return true;
    }
    log(spdlog::level::err, "HTTP " + std::to_string(resp->status) + " " + resp->body);
    // The same request is refused again, but not for these reasons.
    return resp->status < 500 && resp->status != 401 && resp->status != 403 && resp->status != 429;
}

bool Distributor::notified(const std::string& amf,
                           const std::vector<std::uint8_t>& ngap,
                           const json& data) {
    const auto message = warning::read(ngap);
    if (!message.has_value() || message->request) {
        return false;
    }
    const bool restart = message->procedure == warning::kPwsRestart;
    if (!restart && message->procedure != warning::kPwsFailure) {
        const auto silent =
            data.value("/n2InfoContainer/pwsInfo/bcEmptyAreaList"_json_pointer, json::array());
        warnings_.answered(*message, silent.empty() ? json() : silent.front());
        return true;
    }
    warnings_.lost(message->cells);
    spdlog::warn("cbcf: a gNB of AMF {} reports a {} of its warnings, {} cells",
                 amf,
                 restart ? "restart" : "failure",
                 message->cells.size());
    if (restart && message->gnb.has_value()) {
        {
            const std::lock_guard lock(mutex_);
            const auto node = node_json(*message->gnb);
            const bool waits = std::ranges::any_of(
                restarted_, [&](const Restarted& r) { return r.amf == amf && r.node == node; });
            if (!waits && restarted_.size() < kMostRestarted) {
                restarted_.push_back({amf, node});
            }
        }
        wake();
    }
    return true;
}

} // namespace cbcf
