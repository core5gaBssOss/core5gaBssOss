#include "ims_repository.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/problem_details.hpp"
#include "sbi_core/uri.hpp"

#include <algorithm>
#include <vector>

#include "TS29562_Nhss_imsSDM.hpp"
#include "aka_crypto/eap_aka_prime.hpp"

namespace hss {
namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

constexpr const char* kSdm = "/nhss-ims-sdm/v1";
constexpr std::int64_t kLastSequence = 65535;

std::int64_t next(std::int64_t sequence) {
    return sequence >= kLastSequence ? 1 : sequence + 1;
}

json body_of(const ImsRepository::Entry& entry) {
    return {{"sequenceNumber", entry.sequence}, {"serviceData", entry.data}};
}

http2::Response not_found(const std::string& what, const char* cause) {
    return http2::problem_response(404, "Not Found", what, cause);
}

http2::Response no_data() {
    return not_found("no repository data for this service indication", "DATA_NOT_FOUND");
}

http2::Response wrong_ie(const std::string& pointer, const std::string& reason) {
    return http2::problem_response(
        400,
        "Bad Request",
        pointer + ": " + reason,
        "MANDATORY_IE_INCORRECT",
        {sbi_core::invalid_body_ie(json::json_pointer(pointer), reason)});
}

// The public identity in {imsUeId}, if it has a subscription here (5.3.2.7.2: a private identity
// has no repository data).
std::optional<std::string> known_impu(const ImsStore& ims, const http2::Request& req) {
    const auto& ue_id = req.path_params.at("imsUeId");
    const auto impu = ue_id.starts_with("impu-") ? ue_id.substr(5) : ue_id;
    const auto view = ims.view("impu-" + impu);
    return view ? std::optional(impu) : std::nullopt;
}

http2::Response refusal(const ImsRepository::Refused& refused) {
    if (const auto* sync = std::get_if<ImsRepository::OutOfSync>(&refused)) {
        return http2::problem_response(409,
                                       "Conflict",
                                       "the stored data has the sequence number " +
                                           std::to_string(sync->stored),
                                       "OUT_OF_SYNC");
    }
    if (std::holds_alternative<ImsRepository::TooMuch>(refused)) {
        return http2::problem_response(
            413, "Content Too Large", "too much repository data", "TOO_MUCH_DATA");
    }
    return http2::problem_response(
        500, "Internal Server Error", "no room for more repository data", "INSUFFICIENT_RESOURCES");
}

} // namespace

tl::expected<bool, ImsRepository::Refused> ImsRepository::put(const std::string& consumer,
                                                              const std::string& impu,
                                                              const std::string& service,
                                                              Entry entry) {
    if (entry.data.size() > max_octets_) {
        return tl::unexpected(Refused{TooMuch{}});
    }
    const std::scoped_lock lock(mutex_);
    const Key key{impu, service};
    const auto it = entries_.find(key);
    if (it != entries_.end()) {
        if (entry.sequence != next(it->second.sequence)) {
            return tl::unexpected(Refused{OutOfSync{it->second.sequence}});
        }
        it->second = std::move(entry);
        return false;
    }
    if (const auto full = quota_.try_admit(quota_key(key), consumer)) {
        return tl::unexpected(Refused{*full});
    }
    entries_.emplace(key, std::move(entry));
    return true;
}

std::optional<ImsRepository::Entry> ImsRepository::get(const std::string& impu,
                                                       const std::string& service) const {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find({impu, service});
    return it == entries_.end() ? std::nullopt : std::optional(it->second);
}

bool ImsRepository::remove(const std::string& impu, const std::string& service) {
    const std::scoped_lock lock(mutex_);
    const Key key{impu, service};
    if (entries_.erase(key) == 0) {
        return false;
    }
    quota_.release(quota_key(key));
    return true;
}

std::optional<std::string> add_configured(ImsRepository& repository, const json& ims_subscription) {
    try {
        for (const auto& set : ims_subscription.at("implicitRegistrationSets")) {
            for (const auto& identity : set.at("publicIdentities")) {
                const auto impu = identity.at("impu").get<std::string>();
                for (const auto& item : identity.value("repositoryData", json::array())) {
                    const auto service = item.at("serviceIndication").get<std::string>();
                    const auto text = item.at("data").dump();
                    const auto stored = repository.put(
                        {},
                        impu,
                        service,
                        {.sequence = 0,
                         .data = aka_crypto::eap::base64_encode({text.begin(), text.end()})});
                    if (!stored) {
                        return "the repository data " + service + " of " + impu +
                               " is there twice, is too long, or the store is full";
                    }
                }
            }
        }
    } catch (const json::exception& e) {
        return std::string("repositoryData: ") + e.what();
    }
    return std::nullopt;
}

void add_ims_repository_routes(http2::Server& server,
                               const ImsStore& ims,
                               ImsRepository& repository,
                               const std::string& self_base) {
    const auto list = std::string(kSdm) + "/{imsUeId}/repository-data";
    const auto one = list + "/{serviceIndication}";
    // Runs `handler` with the public identity, or answers that there is none.
    const auto add = [&server, &ims](const char* method, const std::string& path, auto handler) {
        server.add_route(method, path, [&ims, handler](const http2::Request& req) {
            const auto impu = known_impu(ims, req);
            return impu ? handler(*impu, req)
                        : not_found("no IMS subscription for this public identity",
                                    "USER_NOT_FOUND");
        });
    };
    add("GET", list, [&repository](const std::string& impu, const http2::Request& req) {
        auto found = json::object();
        std::size_t asked = 0;
        const auto range = req.query_params.equal_range("service-indications");
        for (auto it = range.first; it != range.second; ++it) {
            for (const auto& service : http2::split_form_array(it->second)) {
                ++asked;
                if (const auto entry = repository.get(impu, service)) {
                    found[service] = body_of(*entry);
                }
            }
        }
        if (asked == 0) {
            return http2::problem_response(400,
                                           "Bad Request",
                                           "service-indications is required",
                                           "MANDATORY_QUERY_PARAM_MISSING");
        }
        return found.empty()
                   ? no_data()
                   : http2::Response::json(200, json{{"repositoryDataMap", found}}.dump());
    });
    add("GET", one, [&repository](const std::string& impu, const http2::Request& req) {
        const auto entry = repository.get(impu, req.path_params.at("serviceIndication"));
        return entry ? http2::Response::json(200, body_of(*entry).dump()) : no_data();
    });
    add("PUT",
        one,
        [&repository, base = self_base + kSdm](const std::string& impu, const http2::Request& req) {
            http2::Response err;
            const auto body = http2::parse_json_body<sbi_gen::RepositoryData>(req, err);
            if (!body) {
                return err;
            }
            const ImsRepository::Entry entry{.sequence = body->sequenceNumber,
                                             .data = body->serviceData};
            if (entry.sequence < 0 || entry.sequence > kLastSequence) {
                return wrong_ie("/sequenceNumber", "not from 0 to 65535");
            }
            if (!aka_crypto::eap::base64_decode(entry.data)) {
                return wrong_ie("/serviceData", "not base64");
            }
            const auto& service = req.path_params.at("serviceIndication");
            const auto stored = repository.put(req.token_sub, impu, service, entry);
            if (!stored) {
                return refusal(stored.error());
            }
            auto resp = http2::Response::json(*stored ? 201 : 200, body_of(entry).dump());
            if (*stored) {
                resp.headers.emplace(
                    "location",
                    base + "/" + sbi_core::uri::encode_path_segment(req.path_params.at("imsUeId")) +
                        "/repository-data/" + sbi_core::uri::encode_path_segment(service));
            }
            return resp;
        });
    add("DELETE", one, [&repository](const std::string& impu, const http2::Request& req) {
        if (!repository.remove(impu, req.path_params.at("serviceIndication"))) {
            return no_data();
        }
        http2::Response r;
        r.status = 204;
        return r;
    });
}

} // namespace hss
