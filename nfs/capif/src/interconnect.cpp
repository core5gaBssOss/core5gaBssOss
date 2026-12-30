#include "interconnect.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <nlohmann/json.hpp>
#include <utility>

namespace capif {

using nlohmann::json;

tl::expected<std::vector<Peer>, std::string> parse_peers(const json& setting) {
    std::vector<Peer> out;
    std::set<std::string> ids;
    std::set<std::string> names;
    try {
        for (const auto& p : setting) {
            Peer one;
            p.at("ccf_id").get_to(one.ccf_id);
            p.at("base_url").get_to(one.base_url);
            p.at("certificate_cn").get_to(one.cert_cn);
            p.at("provider_domain").get_to(one.provider_domain);
            p.at("same_provider").get_to(one.same_provider);
            if (one.ccf_id.empty() || one.cert_cn.empty() || one.provider_domain.empty()) {
                return tl::unexpected(std::string(
                    "ccf_id, certificate_cn and provider_domain shall not be empty"));
            }
            if (!one.base_url.starts_with("https://") || one.base_url.ends_with('/')) {
                return tl::unexpected(one.ccf_id +
                                      ": base_url: an https URL without a slash at its end");
            }
            if (!ids.insert(one.ccf_id).second || !names.insert(one.cert_cn).second) {
                return tl::unexpected(one.ccf_id + ": its ccf_id or certificate_cn is there twice");
            }
            out.push_back(std::move(one));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    return out;
}

std::string domain_of(const Peer& peer) {
    return "ccf:" + peer.ccf_id;
}

bool shared_with(const sbi_gen::ServiceAPIDescription& api, const Peer& peer) {
    if (!api.shareableInfo || !api.shareableInfo->isShareable) {
        return false;
    }
    const auto listed = [](const std::optional<std::vector<std::string>>& list,
                           const std::string& name) {
        return list && std::ranges::find(*list, name) != list->end();
    };
    if (api.pubApiPath && listed(api.pubApiPath->ccfIds, peer.ccf_id)) {
        return false;
    }
    return !api.shareableInfo->capifProvDoms ||
           listed(api.shareableInfo->capifProvDoms, peer.provider_domain);
}

json shared_form(const sbi_gen::ServiceAPIDescription& api,
                 const Peer& peer,
                 const std::string& own_ccf_id) {
    json out = api;
    out.erase("apiId");
    out.erase("supportedFeatures");
    out.erase("ccfId");
    out.erase("pubApiPath");
    if (peer.same_provider) {
        // "it shall be provided by the CCF when publishing the service API to other CCF via the
        // CAPIF-6 reference point"
        auto path = api.pubApiPath && api.pubApiPath->ccfIds ? *api.pubApiPath->ccfIds
                                                             : std::vector<std::string>{};
        path.push_back(own_ccf_id);
        out["pubApiPath"] = {{"ccfIds", path}};
    } else {
        // "Only one CAPIF provider domain information shall be provided via the CAPIF-6e
        // interface"
        out["shareableInfo"] = {{"isShareable", true},
                                {"capifProvDoms", json::array({peer.provider_domain})}};
    }
    out["supportedFeatures"] = "80"; // RNAA: "grantTypes" is told
    return out;
}

Interconnect::Interconnect(CapifStore& store,
                           std::vector<Peer> peers,
                           std::string own_ccf_id,
                           sbi_core::http2::TlsConfig tls)
    : store_(store), peers_(std::move(peers)), own_ccf_id_(std::move(own_ccf_id)),
      client_(std::move(tls)) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    if (!peers_.empty()) {
        thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
    }
}

Interconnect::~Interconnect() {
    stop();
}

void Interconnect::stop() {
    thread_.request_stop();
    if (thread_.joinable()) {
        thread_.join();
    }
}

const Peer* Interconnect::by_certificate(const std::string& cn) const {
    const auto p = std::ranges::find(peers_, cn, &Peer::cert_cn);
    return cn.empty() || p == peers_.end() ? nullptr : &*p;
}

const Peer* Interconnect::by_ccf_id(const std::string& ccf_id) const {
    const auto p = std::ranges::find(peers_, ccf_id, &Peer::ccf_id);
    return p == peers_.end() ? nullptr : &*p;
}

const Peer* Interconnect::by_domain(const std::string& domain) const {
    return domain.starts_with("ccf:") ? by_ccf_id(domain.substr(4)) : nullptr;
}

void Interconnect::changed() {
    {
        const std::lock_guard lock(mutex_);
        changed_ = true;
    }
    more_.notify_all();
}

std::optional<std::string> Interconnect::id_at(const Peer& peer, const std::string& api_id) {
    const auto all = store_.shared_at(peer.ccf_id);
    const auto one = all.find(api_id);
    if (one == all.end()) {
        return std::nullopt;
    }
    return json::parse(one->second).value("id", "");
}

tl::expected<sbi_core::http2::ClientResponse, std::string>
Interconnect::send(const Peer& peer,
                   const std::string& method,
                   const std::string& path,
                   const std::string& body,
                   const std::string& type) {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = peer.base_url + path;
    if (!body.empty()) {
        req.headers.emplace("content-type", type);
        req.body = body;
    }
    return client_.send(req);
}

// Makes the peer's list of this one's service APIs what it shall be. False: not all of it is done.
bool Interconnect::level(const Peer& peer) {
    const auto root = "/published-apis/v1/" + own_ccf_id_ + "/service-apis";
    std::map<std::string, std::string> wanted;
    for (const auto& doc : store_.service_apis()) {
        const auto from = by_ccf_id(doc.value("apfId", ""));
        if (from != nullptr && (from->ccf_id == peer.ccf_id || !peer.same_provider)) {
            continue; // back to where it came from, or on to a third operator
        }
        const auto api = doc.at("api").get<sbi_gen::ServiceAPIDescription>();
        if (api.apiId && shared_with(api, peer)) {
            wanted[*api.apiId] = shared_form(api, peer, own_ccf_id_).dump();
        }
    }
    bool good = true;
    const auto fail = [&](const std::string& what, const auto& answer) {
        spdlog::warn("capif: {} at {}: {}",
                     what,
                     peer.ccf_id,
                     answer ? "status " + std::to_string(answer->status) + " " + answer->body
                            : answer.error());
        good = false;
    };
    const auto there = store_.shared_at(peer.ccf_id);
    for (const auto& [api_id, kept] : there) {
        const auto id = json::parse(kept).value("id", "");
        if (!wanted.contains(api_id)) {
            const auto r = send(peer, "DELETE", root + "/" + id);
            if (!r || (r->status != 204 && r->status != 404)) {
                fail("a service API is not unpublished", r);
                continue;
            }
            store_.forget_shared(peer.ccf_id, api_id);
        }
    }
    for (const auto& [api_id, form] : wanted) {
        const auto old = there.find(api_id);
        const auto kept = old == there.end() ? json() : json::parse(old->second);
        if (!kept.is_null() && kept.value("form", "") == form) {
            continue;
        }
        if (!kept.is_null()) {
            const auto id = kept.value("id", "");
            const auto r = send(peer, "PUT", root + "/" + id, form);
            if (r && r->status == 200) {
                store_.set_shared(peer.ccf_id, api_id, json{{"id", id}, {"form", form}}.dump());
                continue;
            }
            if (!r || r->status != 404) {
                fail("a service API is not updated", r);
                continue;
            }
        }
        const auto r = send(peer, "POST", root, form);
        const auto body = r ? json::parse(r->body, nullptr, false) : json();
        if (!r || r->status != 201 || !body.is_object()) {
            fail("a service API is not published", r);
            continue;
        }
        store_.set_shared(
            peer.ccf_id, api_id, json{{"id", body.value("apiId", "")}, {"form", form}}.dump());
    }
    return good;
}

void Interconnect::run(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        {
            const std::lock_guard lock(mutex_);
            changed_ = false;
        }
        bool good = true;
        for (const auto& peer : peers_) {
            try {
                good = level(peer) && good;
            } catch (const std::exception& e) {
                spdlog::error("capif: interconnection with {}: {}", peer.ccf_id, e.what());
                good = false;
            }
        }
        std::unique_lock lock(mutex_);
        more_.wait_for(lock, stop, std::chrono::seconds(good ? 60 : 5), [this] {
            return changed_;
        });
    }
}

} // namespace capif
